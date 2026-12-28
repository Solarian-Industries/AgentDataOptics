// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "ADO/ADO_LocomotionVat.h"

#if ADO_WITH_LOCOMOTION_VAT

#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "Animation/AnimSequence.h"
#include "Animation/AnimSequenceBase.h"
#include "Animation/AnimSingleNodeInstance.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Engine/World.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"

namespace ADO_NS
{
	FLocomotionVatReport RunLocomotionVatDataOptics(
		UPrimitiveComponent* TargetComponent,
		UAnimSequenceBase* OptionalAnimationAsset,
		int32 NumPhases,
		float DurationSec,
		float MinExpectedMotionCm,
		float MaxAllowedJumpMm,
		float MaxAllowedFootSlideCmPerSec,
		const FString& OptionalDiagnosticStripPngPath)
	{
		FLocomotionVatReport Report;
		if (!IsValid(TargetComponent) || !IsValid(TargetComponent->GetWorld()))
		{
			Report.SummaryLog = TEXT("[AgentDataOptics — LocomotionVat] Failed: TargetComponent or World is null.");
			return Report;
		}

		Report.ComponentName = TargetComponent->GetName();
		const int32 SafePhases = FMath::Clamp(NumPhases, 2, 64);
		float SafeDuration = FMath::Max(DurationSec, 0.05f);

		UWorld* TargetWorld = TargetComponent->GetWorld();
		TWeakObjectPtr<UPrimitiveComponent> WeakTargetComp(TargetComponent);
		TWeakObjectPtr<UWorld> WeakTargetWorld(TargetWorld);
		const double SavedWorldTimeSeconds = TargetWorld->TimeSeconds;
		const double SavedWorldRealTimeSeconds = TargetWorld->RealTimeSeconds;
		bool bMutatedWorldTime = false;

		USkinnedMeshComponent* SkinnedComp = Cast<USkinnedMeshComponent>(TargetComponent);
		USkeletalMeshComponent* TargetSkelComp = Cast<USkeletalMeshComponent>(TargetComponent);
		// Resolve transitive LeaderPoseComponent + zero-link IKRetarget / CopyPoseFromMesh animation drivers!
		USkeletalMeshComponent* BaseForDriver = TargetSkelComp;
		if (!BaseForDriver && SkinnedComp)
		{
			USkinnedMeshComponent* CurL = SkinnedComp->LeaderPoseComponent.Get();
			for (int32 Hop = 0; Hop < 8 && IsValid(CurL); ++Hop)
			{
				if (USkeletalMeshComponent* LSkel = Cast<USkeletalMeshComponent>(CurL))
				{
					BaseForDriver = LSkel;
					break;
				}
				CurL = CurL->LeaderPoseComponent.Get();
			}
		}
		TArray<USkeletalMeshComponent*> IntermediateAnimComps;
		USkeletalMeshComponent* SkelComp = BaseForDriver
			? ResolveExternalAnimationDriverComponent(BaseForDriver, nullptr, &IntermediateAnimComps)
			: nullptr;
		const bool bHasExternalDriver = (SkelComp != nullptr && BaseForDriver != nullptr && SkelComp != BaseForDriver);
		TWeakObjectPtr<USkinnedMeshComponent> WeakSkinnedComp(SkinnedComp);
		TWeakObjectPtr<USkeletalMeshComponent> WeakSkelComp(SkelComp);
		TWeakObjectPtr<USkeletalMeshComponent> WeakBaseSkelComp(BaseForDriver);
		TArray<TWeakObjectPtr<USkeletalMeshComponent>> WeakIntermediateComps;
		TArray<FScopedSkeletalAuditGuard> ExtraChainGuards;
		if (bHasExternalDriver)
		{
			FSkeletalAuditGuardOptions ChainOpts;
			ChainOpts.bEnableEditorAnimation = true;
			ChainOpts.bSuppressNotifies = true;
			ChainOpts.bDisableURO = true;
			ChainOpts.bUnpauseAnims = true;
			ChainOpts.bForceAlwaysTickPose = true;
			ChainOpts.bForceEnableAnimation = (OptionalAnimationAsset != nullptr);
			for (USkeletalMeshComponent* IC : IntermediateAnimComps)
			{
				if (IsValid(IC) && IC != SkelComp && IC != BaseForDriver)
				{
					WeakIntermediateComps.Add(IC);
					ExtraChainGuards.Emplace(IC, ChainOpts);
				}
			}
			ExtraChainGuards.Emplace(BaseForDriver, ChainOpts);
		}
		const EAnimationMode::Type SavedAnimMode = SkelComp ? SkelComp->GetAnimationMode() : EAnimationMode::AnimationBlueprint;
		const FSingleAnimationPlayData SavedAnimData = SkelComp ? SkelComp->AnimationData : FSingleAnimationPlayData();
#if WITH_EDITOR
		const bool bSavedUpdateInEditor = SkelComp ? SkelComp->GetUpdateAnimationInEditor() : false;
#endif
		const bool bSavedEnableAnimation = SkelComp ? static_cast<bool>(SkelComp->bEnableAnimation) : true;
		const bool bSavedSuppressNotifies = SkelComp ? static_cast<bool>(SkelComp->bSuppressNotifyEventDispatch) : false;
		const bool bSavedEnableURO = SkelComp ? static_cast<bool>(SkelComp->bEnableUpdateRateOptimizations) : false;
		const bool bSavedPauseAnims = SkelComp ? static_cast<bool>(SkelComp->bPauseAnims) : false;
		const EVisibilityBasedAnimTickOption SavedVisTick = SkelComp ? SkelComp->VisibilityBasedAnimTickOption : EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
		const float SavedGlobalAnimRateScale = SkelComp ? SkelComp->GlobalAnimRateScale : 1.0f;
		UAnimSingleNodeInstance* SavedSNI = (SkelComp && SavedAnimMode == EAnimationMode::AnimationSingleNode) ? SkelComp->GetSingleNodeInstance() : nullptr;
		const bool bHadSavedSNI = (SavedSNI != nullptr);
		TWeakObjectPtr<UAnimationAsset> SavedSNIAsset = SavedSNI ? SavedSNI->GetCurrentAsset() : SavedAnimData.AnimToPlay.Get();
		const float SavedSNITime = SavedSNI ? SavedSNI->GetCurrentTime() : SavedAnimData.SavedPosition;
		const bool bSavedSNIPlaying = SavedSNI ? SavedSNI->IsPlaying() : SavedAnimData.bSavedPlaying;
		const bool bSavedSNILooping = SavedSNI ? SavedSNI->IsLooping() : SavedAnimData.bSavedLooping;
		const float SavedSNIPlayRate = SavedSNI ? SavedSNI->GetPlayRate() : SavedAnimData.SavedPlayRate;
		const bool bModifiedSkelAnim = (SkelComp && OptionalAnimationAsset);
		bool bAdvancedSkelAnim = false;
		bool bCaptureAnimBpRootMotion = false;

		ON_SCOPE_EXIT
		{
			if (bMutatedWorldTime)
			{
				if (UWorld* LiveWorld = WeakTargetWorld.Get(); IsValid(LiveWorld))
				{
					LiveWorld->TimeSeconds = SavedWorldTimeSeconds;
					LiveWorld->RealTimeSeconds = SavedWorldRealTimeSeconds;
				}
			}
			if (bModifiedSkelAnim || bAdvancedSkelAnim)
			{
				if (USkeletalMeshComponent* LiveSkel = WeakSkelComp.Get(); IsValid(LiveSkel))
				{
					if (SavedAnimMode == EAnimationMode::AnimationSingleNode)
					{
						if (LiveSkel->GetAnimationMode() != EAnimationMode::AnimationSingleNode)
						{
							LiveSkel->SetAnimationMode(EAnimationMode::AnimationSingleNode);
						}
						LiveSkel->AnimationData = SavedAnimData;
						UAnimationAsset* RestoreAsset = bHadSavedSNI ? SavedSNIAsset.Get() : SavedAnimData.AnimToPlay.Get();
						UAnimSingleNodeInstance* CurSNI = LiveSkel->GetSingleNodeInstance();
						if (bModifiedSkelAnim || !CurSNI || CurSNI->GetCurrentAsset() != RestoreAsset)
						{
							LiveSkel->SetAnimation(RestoreAsset);
						}
						LiveSkel->SetPlayRate(SavedSNIPlayRate);
						LiveSkel->SetPosition(SavedSNITime, false);
						if (bSavedSNIPlaying)
						{
							LiveSkel->Play(bSavedSNILooping);
						}
						else
						{
							LiveSkel->Stop();
							if (UAnimSingleNodeInstance* RestoredSNI = LiveSkel->GetSingleNodeInstance())
							{
								RestoredSNI->SetLooping(bSavedSNILooping);
							}
						}
					}
					else if (bModifiedSkelAnim)
					{
						LiveSkel->AnimationData = SavedAnimData;
						LiveSkel->SetAnimationMode(SavedAnimMode);
					}
					LiveSkel->TickAnimation(0.0f, false);
					if (WeakSkelComp.IsValid())
					{
						LiveSkel->RefreshBoneTransforms();
						if (bCaptureAnimBpRootMotion)
						{
							// Drain any residual root motion produced by the diagnostic sweep/restore tick.
							LiveSkel->ConsumeRootMotion();
						}
						FinalizeBoneTransformsAndRefreshFollowers(LiveSkel, /*bMarkRenderDirty=*/true);
						if (bHasExternalDriver)
						{
							for (const TWeakObjectPtr<USkeletalMeshComponent>& WeakIC : WeakIntermediateComps)
							{
								if (USkeletalMeshComponent* IC = WeakIC.Get(); IsValid(IC))
								{
									IC->TickAnimation(0.0f, false);
									if (USkeletalMeshComponent* IC2 = WeakIC.Get(); IsValid(IC2))
									{
										IC2->RefreshBoneTransforms();
										if (USkeletalMeshComponent* IC3 = WeakIC.Get(); IsValid(IC3))
										{
											FinalizeBoneTransformsAndRefreshFollowers(IC3, /*bMarkRenderDirty=*/true);
										}
									}
								}
							}
							if (USkeletalMeshComponent* BaseSkel = WeakBaseSkelComp.Get(); IsValid(BaseSkel) && BaseSkel != WeakSkelComp.Get())
							{
								BaseSkel->TickAnimation(0.0f, false);
								if (USkeletalMeshComponent* BaseSkel2 = WeakBaseSkelComp.Get(); IsValid(BaseSkel2))
								{
									BaseSkel2->RefreshBoneTransforms();
									if (USkeletalMeshComponent* BaseSkel3 = WeakBaseSkelComp.Get(); IsValid(BaseSkel3))
									{
										FinalizeBoneTransformsAndRefreshFollowers(BaseSkel3, /*bMarkRenderDirty=*/true);
									}
								}
							}
						}
						if (USkinnedMeshComponent* LiveSkinned = WeakSkinnedComp.Get(); IsValid(LiveSkinned) && LiveSkinned != WeakSkelComp.Get())
						{
							LiveSkinned->MarkRenderDynamicDataDirty();
						}
						if (USkeletalMeshComponent* SkelForReset = WeakSkelComp.Get(); IsValid(SkelForReset))
						{
							ResetActorClothSimulationsAfterPoseRestore(SkelForReset->GetOwner(), SkelForReset);
						}
						if (USkeletalMeshComponent* LiveSkelFinal = WeakSkelComp.Get(); IsValid(LiveSkelFinal))
						{
#if WITH_EDITOR
							LiveSkelFinal->SetUpdateAnimationInEditor(bSavedUpdateInEditor);
#endif
							LiveSkelFinal->bEnableAnimation = bSavedEnableAnimation;
							LiveSkelFinal->bSuppressNotifyEventDispatch = bSavedSuppressNotifies;
							LiveSkelFinal->bEnableUpdateRateOptimizations = bSavedEnableURO;
							LiveSkelFinal->bPauseAnims = bSavedPauseAnims;
							LiveSkelFinal->VisibilityBasedAnimTickOption = SavedVisTick;
							LiveSkelFinal->GlobalAnimRateScale = SavedGlobalAnimRateScale;
						}
					}
				}
			}
			if (bMutatedWorldTime)
			{
				if (UWorld* LiveWorld = WeakTargetWorld.Get(); IsValid(LiveWorld))
				{
					LiveWorld->SendAllEndOfFrameUpdates();
				}
			}
		};

		float ExplicitAnimEffRate = 1.0f;
		if (SkelComp)
		{
			bAdvancedSkelAnim = true;
#if WITH_EDITOR
			SkelComp->SetUpdateAnimationInEditor(true);
#endif
			SkelComp->bSuppressNotifyEventDispatch = true;
			SkelComp->bEnableUpdateRateOptimizations = false;
			SkelComp->bPauseAnims = false;
			SkelComp->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
			if (SkelComp->GlobalAnimRateScale <= 0.0f)
			{
				SkelComp->GlobalAnimRateScale = 1.0f;
			}
			if (bModifiedSkelAnim)
			{
				// Temporarily enable bEnableAnimation when an explicit animation asset is supplied (otherwise
				// SetAnimationMode/PlayAnimation/SetPosition/TickAnimation all silently no-op in UE 5.9!).
				SkelComp->bEnableAnimation = true;
				SafeDuration = FMath::Max(OptionalAnimationAsset->GetPlayLength(), 0.05f);
				// Fall back to 1.0 when RateScale is ~0 because SetPosition still scrubs 0..PlayLength;
				// clamping 0 -> 1e-3 would stretch PlaybackTimeSec by 1000x and hide real foot skate / jumps.
				const float AbsAssetRate = FMath::Abs(OptionalAnimationAsset->RateScale);
				const float SafeAssetRate = (AbsAssetRate > 1.0e-3f) ? AbsAssetRate : 1.0f;
				ExplicitAnimEffRate = SafeAssetRate * FMath::Max(SkelComp->GlobalAnimRateScale, 1.0e-3f);
				SkelComp->SetAnimationMode(EAnimationMode::AnimationSingleNode);
				if (SkelComp->GetSingleNodeInstance() == nullptr && SkelComp->GetSkeletalMeshAsset() != nullptr)
				{
					SkelComp->InitAnim(/*bForceReinit=*/true);
				}
				SkelComp->PlayAnimation(OptionalAnimationAsset, false);
			}
		}

		const UAnimSequence* RootMotionAnimSeq = OptionalAnimationAsset
			? Cast<UAnimSequence>(OptionalAnimationAsset)
			: ((SavedAnimMode == EAnimationMode::AnimationSingleNode) ? Cast<UAnimSequence>(SavedSNIAsset.Get()) : nullptr);
		const bool bCompensateRootMotion = (SkelComp != nullptr && RootMotionAnimSeq != nullptr && RootMotionAnimSeq->bEnableRootMotion);
		bCaptureAnimBpRootMotion = (SkelComp != nullptr && !bModifiedSkelAnim && !bCompensateRootMotion && SavedAnimMode == EAnimationMode::AnimationBlueprint && SkelComp->bEnableAnimation);
		bool bHasAnimBpRootMotion = false;
		FRootMotionMovementParams AccumulatedLiveRootMotion;
		if (bCaptureAnimBpRootMotion)
		{
			// Drain any stale pre-entry unconsumed root motion so phase 1 does not inherit prior-frame movement.
			SkelComp->ConsumeRootMotion();
		}

		const float StepSec = SafeDuration / static_cast<float>(SafePhases - 1);

		FCaptureSession Session(TargetComponent->GetWorld(), 128);
		const TArray<UPrimitiveComponent*> TargetList = { TargetComponent };
		const bool bUseGpuDepthVat = (Session.HasHardwareRhi() && SkinnedComp == nullptr);
		const bool bVatIsPurelyTranslucent = bUseGpuDepthVat && IsComponentPurelyTranslucentMaterial(TargetComponent);
		struct FVatViewTrackingState
		{
			FVector CamLoc = FVector::ZeroVector;
			FRotator CamRot = FRotator::ZeroRotator;
			TArray<FLinearColor> FirstDepth;
			TArray<FLinearColor> PrevDepth;
			TArray<uint8> FirstFgMask;
			TArray<uint8> PrevFgMask;
			int32 FirstFgCount = 0;
			double FirstCx = 0.0;
			double FirstCy = 0.0;
			int32 PrevFgCount = 0;
			double PrevHalfLeft = 0.0, PrevHalfRight = 0.0, PrevHalfTop = 0.0, PrevHalfBot = 0.0;
		};
		// Fix 2 orthogonal VAT capture cameras (actor Front + orthogonal Side) once from initial bounds so
		// bounds shifts never inject fake camera motion AND motion along the primary camera axis never foreshortens!
		const FBox InitVatBounds = TargetComponent->Bounds.GetBox();
		const FVector FixedVatCenter = InitVatBounds.IsValid ? InitVatBounds.GetCenter() : TargetComponent->GetComponentLocation();
		const float FixedVatSpan = InitVatBounds.IsValid ? FMath::Max(static_cast<float>(InitVatBounds.GetSize().GetMax()), 40.0f) : 160.0f;
		const FIntrinsicCharacterFrame VatFrame = TargetComponent->GetOwner()
			? DeriveActorLookdevFrame(TargetComponent->GetOwner())
			: FIntrinsicCharacterFrame();
		const FVector VatFwdAxis = !VatFrame.FwdAxis.IsNearlyZero() ? VatFrame.FwdAxis : FVector::RightVector;
		const FVector VatSideAxis = !VatFrame.LeftAxis.IsNearlyZero() ? VatFrame.LeftAxis : FVector::ForwardVector;
		const FVector VatUpAxis = !VatFrame.UpAxis.IsNearlyZero() ? VatFrame.UpAxis : FVector::UpVector;
		FVatViewTrackingState VatViews[2];
		VatViews[0].CamLoc = FixedVatCenter + VatFwdAxis * (static_cast<double>(FixedVatSpan) * 2.2);
		VatViews[0].CamRot = FRotationMatrix::MakeFromXZ((FixedVatCenter - VatViews[0].CamLoc).GetSafeNormal(), VatUpAxis).Rotator();
		VatViews[1].CamLoc = FixedVatCenter + VatSideAxis * (static_cast<double>(FixedVatSpan) * 2.2);
		VatViews[1].CamRot = FRotationMatrix::MakeFromXZ((FixedVatCenter - VatViews[1].CamLoc).GetSafeNormal(), VatUpAxis).Rotator();
		const float VatMaxDepthFg = FixedVatSpan * 6.0f;

		TArray<FVector> FirstPositions;
		TArray<FVector> PrevPositions;
		int32 FirstActiveLod = INDEX_NONE;
		float PrevValidTimeSec = -1.0f;
		struct FRestEdge { int32 A; int32 B; float RestLenCm; };
		TArray<FRestEdge> SampledRestEdges;
		bool bDetectedEdgeTearExplosion = false;
		bool bDetectedNonFiniteVertex = false;
		// Even on the GPU Depth VAT path (where hardware rasterizers silently clip NaN triangles),
		// verify base mesh vertices are finite so corrupted NaN assets fail as SKINNING_OR_VAT_SPIKE_EXPLOSION.
		if (bUseGpuDepthVat)
		{
			FActualGpuMeshReadbackData BaseVatGeom;
			if (ExtractActualWorldGeometryForPrimitive(TargetComponent, BaseVatGeom))
			{
				for (const FVector& P : BaseVatGeom.WorldPositions)
				{
					if (P.ContainsNaN() || !FMath::IsFinite(P.X) || !FMath::IsFinite(P.Y) || !FMath::IsFinite(P.Z))
					{
						bDetectedNonFiniteVertex = true;
						break;
					}
				}
			}
		}

		// Resolve left/right foot bones if evaluating a skeletal character (avoids false skate from L<->R weight transfer).
		// Supports UE Mannequin/MetaHuman, Mixamo, Rigify, Biped, CC4, and generic token-based naming conventions.
		FName LeftFootBone = NAME_None;
		FName RightFootBone = NAME_None;
		if (SkelComp)
		{
			static const FName LeftCandidates[] = {
				FName("foot_l"), FName("LeftFoot"), FName("mixamorig:LeftFoot"), FName("Bip01_L_Foot"), FName("CC_Base_L_Foot"), FName("foot.L"),
				FName("ball_l"), FName("LeftToeBase"), FName("calf_l")
			};
			static const FName RightCandidates[] = {
				FName("foot_r"), FName("RightFoot"), FName("mixamorig:RightFoot"), FName("Bip01_R_Foot"), FName("CC_Base_R_Foot"), FName("foot.R"),
				FName("ball_r"), FName("RightToeBase"), FName("calf_r")
			};
			for (const FName& N : LeftCandidates)
			{
				if (SkelComp->GetBoneIndex(N) != INDEX_NONE) { LeftFootBone = N; break; }
			}
			for (const FName& N : RightCandidates)
			{
				if (SkelComp->GetBoneIndex(N) != INDEX_NONE) { RightFootBone = N; break; }
			}
			if ((LeftFootBone == NAME_None || RightFootBone == NAME_None) && SkelComp->GetSkeletalMeshAsset())
			{
				const bool bSearchLeft = (LeftFootBone == NAME_None);
				const bool bSearchRight = (RightFootBone == NAME_None);
				const FReferenceSkeleton& RefSkel = SkelComp->GetSkeletalMeshAsset()->GetRefSkeleton();
				int32 BestLeftScore = 0, BestRightScore = 0;
				for (int32 bi = 0; bi < RefSkel.GetRawBoneNum(); ++bi)
				{
					const FName BName = RefSkel.GetBoneName(bi);
					const FString Lower = BName.ToString().ToLower();
					if (Lower.Contains(TEXT("ik")) || Lower.Contains(TEXT("vb")) || Lower.Contains(TEXT("target"))) continue;
					int32 PartScore = 0;
					if (Lower.Contains(TEXT("foot")) || Lower.Contains(TEXT("ankle"))) PartScore = 30;
					else if (Lower.Contains(TEXT("ball")) || Lower.Contains(TEXT("toe"))) PartScore = 20;
					else if (Lower.Contains(TEXT("calf")) || Lower.Contains(TEXT("shin"))) PartScore = 10;
					if (PartScore == 0) continue;

					const bool bIsLeft = Lower.Contains(TEXT("left")) || Lower.EndsWith(TEXT("_l")) || Lower.EndsWith(TEXT(".l")) ||
						Lower.StartsWith(TEXT("l_")) || Lower.Contains(TEXT("_l_"));
					const bool bIsRight = Lower.Contains(TEXT("right")) || Lower.EndsWith(TEXT("_r")) || Lower.EndsWith(TEXT(".r")) ||
						Lower.StartsWith(TEXT("r_")) || Lower.Contains(TEXT("_r_"));
					if (bSearchLeft && bIsLeft && !bIsRight && PartScore > BestLeftScore)
					{
						BestLeftScore = PartScore;
						LeftFootBone = BName;
					}
					else if (bSearchRight && bIsRight && !bIsLeft && PartScore > BestRightScore)
					{
						BestRightScore = PartScore;
						RightFootBone = BName;
					}
				}
			}
			Report.bUsedSkeletalFootBones = (LeftFootBone != NAME_None || RightFootBone != NAME_None);
		}

		// Facing-axis-invariant 2-means spatial foot clustering in XY (works for +X/+Y/-Y/arbitrary-yaw rigs & VAT meshes).
		// Optionally outputs the local indices assigned to Cluster A / Cluster B so constant-topology meshes can
		// evaluate exact vertex-to-vertex ground contact across phases with zero handover ambiguity.
		auto ExtractTwoFootClusters = [](
			const TArray<FVector>& LowPts,
			FVector& OutA,
			bool& bOutHasA,
			FVector& OutB,
			bool& bOutHasB,
			TArray<int32>* OutLocalIdxA = nullptr,
			TArray<int32>* OutLocalIdxB = nullptr)
		{
			bOutHasA = false;
			bOutHasB = false;
			if (OutLocalIdxA) OutLocalIdxA->Reset();
			if (OutLocalIdxB) OutLocalIdxB->Reset();
			if (LowPts.IsEmpty()) return;

			FVector Centroid = FVector::ZeroVector;
			for (const FVector& P : LowPts) Centroid += P;
			Centroid /= static_cast<double>(LowPts.Num());

			// Deterministic O(N) farthest-pair XY seeding
			int32 SeedA = 0;
			double BestD2A = -1.0;
			for (int32 i = 0; i < LowPts.Num(); ++i)
			{
				const double Dx = LowPts[i].X - Centroid.X;
				const double Dy = LowPts[i].Y - Centroid.Y;
				const double D2 = Dx * Dx + Dy * Dy;
				if (D2 > BestD2A) { BestD2A = D2; SeedA = i; }
			}
			int32 SeedB = SeedA;
			double BestD2B = -1.0;
			for (int32 i = 0; i < LowPts.Num(); ++i)
			{
				const double Dx = LowPts[i].X - LowPts[SeedA].X;
				const double Dy = LowPts[i].Y - LowPts[SeedA].Y;
				const double D2 = Dx * Dx + Dy * Dy;
				if (D2 > BestD2B) { BestD2B = D2; SeedB = i; }
			}
			// Helper: refine cluster centroid to its own lowest-4cm sole points so multi-height foot+ankle
			// clusters (e.g. GPU VAT depth band) preserve exact planted vs. lifted sole Z per foot.
			auto ComputeSoleCentroid = [&LowPts](const TArray<int32>& Members, const FVector& Fallback) -> FVector
			{
				if (Members.IsEmpty()) return Fallback;
				double ClMinZ = 1e12;
				for (int32 idx : Members) ClMinZ = FMath::Min(ClMinZ, LowPts[idx].Z);
				FVector Sum = FVector::ZeroVector;
				int32 Cnt = 0;
				for (int32 idx : Members)
				{
					if (LowPts[idx].Z <= ClMinZ + 4.0)
					{
						Sum += LowPts[idx];
						++Cnt;
					}
				}
				return (Cnt > 0) ? (Sum / static_cast<double>(Cnt)) : Fallback;
			};

			// Single planted foot or compact single contact (< 6 cm XY span): keep one clean cluster
			if (BestD2B < 36.0)
			{
				TArray<int32> AllIdx;
				AllIdx.Reserve(LowPts.Num());
				for (int32 i = 0; i < LowPts.Num(); ++i) AllIdx.Add(i);
				OutA = ComputeSoleCentroid(AllIdx, Centroid);
				bOutHasA = true;
				if (OutLocalIdxA) *OutLocalIdxA = MoveTemp(AllIdx);
				return;
			}

			FVector CA = LowPts[SeedA];
			FVector CB = LowPts[SeedB];
			int32 CountA = 0, CountB = 0;
			TArray<int32> MembersA, MembersB;
			for (int32 Iter = 0; Iter < 3; ++Iter)
			{
				FVector SumA = FVector::ZeroVector, SumB = FVector::ZeroVector;
				CountA = 0;
				CountB = 0;
				const bool bFinalIter = (Iter == 2);
				if (bFinalIter)
				{
					MembersA.Reset();
					MembersB.Reset();
				}
				for (int32 i = 0; i < LowPts.Num(); ++i)
				{
					const FVector& P = LowPts[i];
					const double DA2 = FMath::Square(P.X - CA.X) + FMath::Square(P.Y - CA.Y);
					const double DB2 = FMath::Square(P.X - CB.X) + FMath::Square(P.Y - CB.Y);
					if (DA2 <= DB2)
					{
						SumA += P;
						++CountA;
						if (bFinalIter) MembersA.Add(i);
					}
					else
					{
						SumB += P;
						++CountB;
						if (bFinalIter) MembersB.Add(i);
					}
				}
				if (CountA > 0) CA = SumA / static_cast<double>(CountA);
				if (CountB > 0) CB = SumB / static_cast<double>(CountB);
			}
			if (CountA > 0)
			{
				OutA = ComputeSoleCentroid(MembersA, CA);
				bOutHasA = true;
				if (OutLocalIdxA) *OutLocalIdxA = MoveTemp(MembersA);
			}
			if (CountB > 0)
			{
				OutB = ComputeSoleCentroid(MembersB, CB);
				bOutHasB = true;
				if (OutLocalIdxB) *OutLocalIdxB = MoveTemp(MembersB);
			}
		};

		struct FFootPairPhase
		{
			FVector LeftPos = FVector::ZeroVector;
			bool bHasLeft = false;
			FVector RightPos = FVector::ZeroVector;
			bool bHasRight = false;
			FVector LeftSharedCurPos = FVector::ZeroVector;
			FVector LeftSharedPrevPos = FVector::ZeroVector;
			bool bHasLeftSharedContact = false;
			FVector RightSharedCurPos = FVector::ZeroVector;
			FVector RightSharedPrevPos = FVector::ZeroVector;
			bool bHasRightSharedContact = false;
			bool bUsedExactMeshContactTracking = false;
			FVector2D PelvisXY = FVector2D::ZeroVector;
			bool bHasPelvis = false;
		};
		int32 PrevActiveLod = INDEX_NONE;
		double PrevMeshMinZ = 1e12;
		bool bHasPrevMeshMinZ = false;
		FTransform PrevPhaseRootMotionOrig = FTransform::Identity;
		FTransform PrevPhaseRootMotionNew = FTransform::Identity;
		bool bPrevPhaseAppliedRootMotion = false;
		FName PelvisBone = NAME_None;
		if (SkelComp)
		{
			// Never include "root" here: standard pinned-origin rigs keep "root" at (0,0,0) while hips/body slide;
			// rigs without a named pelvis/hips bone cleanly fall through to the skinned vertex centroid!
			static const FName PelvisCandidates[] = {
				FName("pelvis"), FName("Hips"), FName("mixamorig:Hips"), FName("Bip01_Pelvis"), FName("Bip001_Pelvis"),
				FName("CC_Base_Pelvis"), FName("DEF-hips"), FName("J_Bip_C_Hips"), FName("hips")
			};
			for (const FName& N : PelvisCandidates)
			{
				if (SkelComp->GetBoneIndex(N) != INDEX_NONE) { PelvisBone = N; break; }
			}
			if (PelvisBone == NAME_None && SkelComp->GetSkeletalMeshAsset())
			{
				const FReferenceSkeleton& RefSkel = SkelComp->GetSkeletalMeshAsset()->GetRefSkeleton();
				for (int32 bi = 0; bi < RefSkel.GetRawBoneNum(); ++bi)
				{
					const FName BName = RefSkel.GetBoneName(bi);
					const FString Lower = BName.ToString().ToLower();
					if (Lower.Contains(TEXT("root")) || Lower.Contains(TEXT("ik")) || Lower.Contains(TEXT("vb")) || Lower.Contains(TEXT("target"))) continue;
					if (Lower.Contains(TEXT("pelvis")) || Lower.Contains(TEXT("hips")))
					{
						PelvisBone = BName;
						break;
					}
				}
			}
		}
		TArray<FFootPairPhase> FootPhases;
		FootPhases.Reserve(SafePhases);
		double GlobalFloorRefZ = 1e12;

		for (int32 p = 0; p < SafePhases; ++p)
		{
			if (!WeakTargetComp.IsValid() || !WeakTargetWorld.IsValid()) break;
			const float T = static_cast<float>(p) * StepSec;
			const float PlaybackTimeSec = bModifiedSkelAnim ? (T / ExplicitAnimEffRate) : T;
			if (SkelComp && OptionalAnimationAsset)
			{
				if (!WeakSkelComp.IsValid()) break;
				SkelComp->SetPosition(T, false);
				SkelComp->TickAnimation(0.0f, false);
				if (!WeakTargetComp.IsValid() || !WeakSkelComp.IsValid()) break;
				SkelComp->RefreshBoneTransforms();
				if (!WeakTargetComp.IsValid() || !WeakSkelComp.IsValid()) break;
				SkelComp->UpdateComponentToWorld();
				FinalizeBoneTransformsAndRefreshFollowers(SkelComp, /*bMarkRenderDirty=*/true);
				if (bHasExternalDriver)
				{
					for (const TWeakObjectPtr<USkeletalMeshComponent>& WeakIC : WeakIntermediateComps)
					{
						if (USkeletalMeshComponent* IC = WeakIC.Get(); IsValid(IC) && IC->IsRegistered())
						{
							IC->TickAnimation(0.0f, false);
							if (!WeakIC.IsValid()) break;
							IC->RefreshBoneTransforms();
							if (!WeakIC.IsValid()) break;
							IC->UpdateComponentToWorld();
							FinalizeBoneTransformsAndRefreshFollowers(IC, /*bMarkRenderDirty=*/true);
						}
					}
					if (USkeletalMeshComponent* BaseSkel = WeakBaseSkelComp.Get(); IsValid(BaseSkel) && BaseSkel != SkelComp)
					{
						BaseSkel->TickAnimation(0.0f, false);
						if (USkeletalMeshComponent* BaseSkel2 = WeakBaseSkelComp.Get(); IsValid(BaseSkel2))
						{
							BaseSkel2->RefreshBoneTransforms();
							if (USkeletalMeshComponent* BaseSkel3 = WeakBaseSkelComp.Get(); IsValid(BaseSkel3))
							{
								BaseSkel3->UpdateComponentToWorld();
								FinalizeBoneTransformsAndRefreshFollowers(BaseSkel3, /*bMarkRenderDirty=*/true);
							}
						}
					}
				}
				if (p > 0)
				{
					if (UPrimitiveComponent* LiveTgtForHelp = WeakTargetComp.Get(); IsValid(LiveTgtForHelp))
					{
						TickActorNonSkeletalHelperComponents(LiveTgtForHelp->GetOwner(), StepSec);
					}
					if (!WeakTargetComp.IsValid()) break;
				}
				if (WeakSkinnedComp.IsValid() && SkinnedComp != SkelComp)
				{
					SkinnedComp->MarkRenderDynamicDataDirty();
				}
			}
			else if (SkelComp)
			{
				if (!WeakSkelComp.IsValid()) break;
				if (p > 0)
				{
					// Extract step-wise root motion via UAnimSequence::ExtractRootMotion BEFORE ticking so
					// looping single-node sequences accumulate smoothly across loop wraps instead of teleporting backwards.
					if (bCompensateRootMotion && SkelComp->bEnableAnimation)
					{
						if (const UAnimSingleNodeInstance* PreSNI = SkelComp->GetSingleNodeInstance(); PreSNI && PreSNI->IsPlaying())
						{
							const float EffDelta = StepSec * PreSNI->GetPlayRate() * RootMotionAnimSeq->RateScale * SkelComp->GlobalAnimRateScale;
							FAnimExtractContext RmCtx;
							RmCtx.CurrentTime = static_cast<double>(PreSNI->GetCurrentTime());
							RmCtx.DeltaTimeRecord.Set(PreSNI->GetCurrentTime(), EffDelta);
							RmCtx.bLooping = PreSNI->IsLooping();
							const FTransform StepRM = RootMotionAnimSeq->ExtractRootMotion(RmCtx);
							if (!StepRM.ContainsNaN())
							{
								AccumulatedLiveRootMotion.Accumulate(StepRM);
							}
						}
					}
					SkelComp->TickAnimation(StepSec, bCaptureAnimBpRootMotion);
					if (!WeakTargetComp.IsValid() || !WeakSkelComp.IsValid()) break;
				}
				SkelComp->RefreshBoneTransforms();
				if (!WeakTargetComp.IsValid() || !WeakSkelComp.IsValid()) break;
				// Consume AnimBlueprint + LinkedInstances root motion AFTER RefreshBoneTransforms() (so multi-threaded
				// AnimBPs have completed ParallelUpdateAnimation + PostUpdateAnimation into ExtractedRootMotion!).
				if (p > 0 && bCaptureAnimBpRootMotion)
				{
					const FRootMotionMovementParams BpRm = SkelComp->ConsumeRootMotion();
					if (BpRm.bHasRootMotion && !BpRm.GetRootMotionTransform().ContainsNaN())
					{
						AccumulatedLiveRootMotion.Accumulate(BpRm);
						bHasAnimBpRootMotion = true;
					}
				}
				SkelComp->UpdateComponentToWorld();
				FinalizeBoneTransformsAndRefreshFollowers(SkelComp, /*bMarkRenderDirty=*/true);
				if (bHasExternalDriver)
				{
					const float ChainDt = (p > 0) ? StepSec : 0.0f;
					for (const TWeakObjectPtr<USkeletalMeshComponent>& WeakIC : WeakIntermediateComps)
					{
						if (USkeletalMeshComponent* IC = WeakIC.Get(); IsValid(IC) && IC->IsRegistered())
						{
							IC->TickAnimation(ChainDt, false);
							if (!WeakIC.IsValid()) break;
							IC->RefreshBoneTransforms();
							if (!WeakIC.IsValid()) break;
							IC->UpdateComponentToWorld();
							FinalizeBoneTransformsAndRefreshFollowers(IC, /*bMarkRenderDirty=*/true);
						}
					}
					if (USkeletalMeshComponent* BaseSkel = WeakBaseSkelComp.Get(); IsValid(BaseSkel) && BaseSkel != SkelComp)
					{
						BaseSkel->TickAnimation(ChainDt, false);
						if (USkeletalMeshComponent* BaseSkel2 = WeakBaseSkelComp.Get(); IsValid(BaseSkel2))
						{
							BaseSkel2->RefreshBoneTransforms();
							if (USkeletalMeshComponent* BaseSkel3 = WeakBaseSkelComp.Get(); IsValid(BaseSkel3))
							{
								BaseSkel3->UpdateComponentToWorld();
								FinalizeBoneTransformsAndRefreshFollowers(BaseSkel3, /*bMarkRenderDirty=*/true);
							}
						}
					}
				}
				if (p > 0)
				{
					if (UPrimitiveComponent* LiveTgtForHelp = WeakTargetComp.Get(); IsValid(LiveTgtForHelp))
					{
						TickActorNonSkeletalHelperComponents(LiveTgtForHelp->GetOwner(), StepSec);
					}
					if (!WeakTargetComp.IsValid()) break;
				}
				if (WeakSkinnedComp.IsValid() && SkinnedComp != SkelComp)
				{
					SkinnedComp->MarkRenderDynamicDataDirty();
				}
				if (p > 0)
				{
					if (UWorld* W = WeakTargetWorld.Get(); IsValid(W))
					{
						W->TimeSeconds += StepSec;
						W->RealTimeSeconds += StepSec;
						bMutatedWorldTime = true;
						W->SendAllEndOfFrameUpdates();
					}
				}
			}
			else if (p > 0)
			{
				TargetComponent->TickComponent(StepSec, LEVELTICK_All, nullptr);
				if (!WeakTargetComp.IsValid()) break;
				if (UWorld* W = WeakTargetWorld.Get(); IsValid(W))
				{
					// Advance world shader time for GPU WPO / AnimToTexture VAT materials (restored cleanly in ON_SCOPE_EXIT)
					W->TimeSeconds += StepSec;
					W->RealTimeSeconds += StepSec;
					bMutatedWorldTime = true;
					W->SendAllEndOfFrameUpdates();
				}
			}
			if (!WeakTargetComp.IsValid() || !WeakTargetWorld.IsValid()) break;

			FActualGpuMeshReadbackData Geom;
			if (Session.HasHardwareRhi() && SkinnedComp)
			{
				USkinnedMeshComponent* PreBody = FindCompanionBodySkinnedComponent(TargetComponent);
				USkinnedMeshComponent* PreFace = PreBody ? FindCompanionFaceSkinnedComponent(PreBody) : nullptr;
				TArray<UPrimitiveComponent*> PrepList;
				if (IsValid(PreBody) && PreBody != TargetComponent) PrepList.AddUnique(PreBody);
				if (IsValid(PreFace) && PreFace != TargetComponent) PrepList.AddUnique(PreFace);
				PrepList.AddUnique(TargetComponent);
				SortComponentsBodyFaceFirst(PrepList);
				Session.PrepareFrameForComponents(PrepList);
				for (UPrimitiveComponent* PreC : PrepList)
				{
					if (IsValid(PreC) && PreC != TargetComponent)
					{
						Session.InvalidateComponentCache(PreC);
						(void)Session.GetOrReadGeometry(PreC);
					}
				}
				const FBox B = TargetComponent->Bounds.GetBox();
				const FVector C = B.IsValid ? B.GetCenter() : TargetComponent->GetComponentLocation();
				const FVector WarmCam = C + FVector(0.0, 120.0, 0.0);
				FAovFrame WarmAov;
				Session.CaptureAovFrame(PrepList, WarmCam, (C - WarmCam).Rotation(), true, 160.0f, false, false, WarmAov);
				Session.InvalidateComponentCache(TargetComponent);
				if (const FActualGpuMeshReadbackData* GpuG = Session.GetOrReadGeometry(TargetComponent))
				{
					Geom = *GpuG;
				}
			}
			else if (bUseGpuDepthVat)
			{
				Session.PrepareFrameForComponents(TargetList);
				const FBox B = TargetComponent->Bounds.GetBox();
				const float ActualStepSec = (PrevValidTimeSec >= 0.0f) ? FMath::Max(PlaybackTimeSec - PrevValidTimeSec, 1.0f / 60.0f) : FMath::Max(StepSec, 1.0f / 60.0f);
				const float LocalFrameNorm = FMath::Min(1.0f, (1.0f / 30.0f) / ActualStepSec);
				const float VatSpikeJumpFloorMm = FMath::Max(MaxAllowedJumpMm * 0.5f, 20.0f);
				const float VatNbDiffFloorCm = FMath::Max(MaxAllowedJumpMm * 0.05f, 2.0f);
				auto IsValidVatFgDepth = [VatMaxDepthFg](float D) -> bool { return FMath::IsFinite(D) && D > 0.5f && D < VatMaxDepthFg; };

				bool bCapturedAnyVatView = false;
				double BestCombinedDispCm = 0.0;
				float BestEffectiveVatJumpMm = 0.0f;
				double CombinedMinWorldZ = 1e12;
				double CombinedWorldSumX = 0.0;
				double CombinedWorldSumY = 0.0;
				int32 CombinedWorldFgCount = 0;
				TArray<FVector> CombinedVatFootPts;

				for (int32 viewIdx = 0; viewIdx < 2; ++viewIdx)
				{
					FVatViewTrackingState& VState = VatViews[viewIdx];
					FAovFrame VatAov;
					if (!Session.CaptureAovFrame(
							TargetList, VState.CamLoc, VState.CamRot, /*bOrtho=*/true, FixedVatSpan * 1.4f,
							/*bBase=*/false, /*bHdr=*/bVatIsPurelyTranslucent, VatAov,
							/*bEnableHairStrands=*/false, /*bDisableEnvironmentBackdrop=*/bVatIsPurelyTranslucent) ||
						VatAov.DepthPixels.Num() != VatAov.Width * VatAov.Height)
					{
						continue;
					}
					bCapturedAnyVatView = true;
					Report.bUsedHardwareRhi = true;
					const int32 VW = VatAov.Width;
					const int32 VH = VatAov.Height;
					const int32 TotalPx = VW * VH;
					const double CmPerPx = static_cast<double>(VatAov.OrthoWidth) / static_cast<double>(FMath::Max(1, VW));
					const double HalfOrtho = static_cast<double>(VatAov.OrthoWidth) * 0.5;
					const FRotationMatrix VatCamBasis(VState.CamRot);
					const FVector VatCamFwd = VatCamBasis.GetScaledAxis(EAxis::X);
					const FVector VatCamRight = VatCamBasis.GetScaledAxis(EAxis::Y);
					const FVector VatCamUp = VatCamBasis.GetScaledAxis(EAxis::Z);
					auto UnprojectVatPixel = [&](int32 Px, int32 Py, float DepthCm) -> FVector
					{
						const double UNdc = ((static_cast<double>(Px) + 0.5) / static_cast<double>(VW)) * 2.0 - 1.0;
						const double VNdc = 1.0 - ((static_cast<double>(Py) + 0.5) / static_cast<double>(VH)) * 2.0;
						return VState.CamLoc + VatCamFwd * static_cast<double>(DepthCm) +
							VatCamRight * (UNdc * HalfOrtho) + VatCamUp * (VNdc * HalfOrtho);
					};

					int32 DepthFgCount = 0;
					for (int32 i = 0; i < TotalPx; ++i)
					{
						if (IsValidVatFgDepth(VatAov.DepthPixels[i].R)) ++DepthFgCount;
					}
					// Translucent GPU VAT meshes skip UE 5.9 SCS_SceneDepth but still render their live WPO silhouette into HdrColorPixels!
					// With bDisableEnvironmentBackdrop=true (Atmosphere/Fog/VolumetricFog/Cloud disabled while SkyLighting & lights stay ON),
					// cleared background pixels are exact deterministic (0,0,0) with zero OrthoFarPlane mismatch or VolumetricFog jitter.
					const bool bUseHdrSilhouetteFallback = (DepthFgCount == 0 && bVatIsPurelyTranslucent && VatAov.HdrColorPixels.Num() == TotalPx);

					TArray<uint8> CurFgMask;
					CurFgMask.SetNumZeroed(TotalPx);
					double DepthDispSumCm = 0.0;
					int32 DepthDispCount = 0;
					int32 CurFgCount = 0;
					double CurSumX = 0.0;
					double CurSumY = 0.0;
					int32 CurMinX = VW, CurMaxX = -1, CurMinY = VH, CurMaxY = -1;
					double ViewMinWorldZ = 1e12;
					int32 XorPxCount = 0;
					int32 UnionFgCount = 0;
					float PeakIsolatedSpikeJumpMm = 0.0f;
					TArray<float> InteriorDepthJumpsMm;
					InteriorDepthJumpsMm.Reserve(TotalPx / 4);
					const bool bHasFirstVat = (VState.FirstFgMask.Num() == TotalPx);
					const bool bHasFirstDepth = (VState.FirstDepth.Num() == TotalPx);

					for (int32 y = 0; y < VH; ++y)
					{
						for (int32 x = 0; x < VW; ++x)
						{
							const int32 i = y * VW + x;
							const float D = VatAov.DepthPixels[i].R;
							bool bCurFg = false;
							if (bUseHdrSilhouetteFallback)
							{
								const FLinearColor& Hc = VatAov.HdrColorPixels[i];
								if (FMath::IsFinite(Hc.R) && FMath::IsFinite(Hc.G) && FMath::IsFinite(Hc.B) &&
									FMath::Max3(Hc.R, Hc.G, Hc.B) > 1.0e-3f)
								{
									bCurFg = true;
								}
							}
							else
							{
								bCurFg = IsValidVatFgDepth(D);
							}
							if (bCurFg)
							{
								CurFgMask[i] = 1;
								++CurFgCount;
								CurSumX += static_cast<double>(x);
								CurSumY += static_cast<double>(y);
								CurMinX = FMath::Min(CurMinX, x);
								CurMaxX = FMath::Max(CurMaxX, x);
								CurMinY = FMath::Min(CurMinY, y);
								CurMaxY = FMath::Max(CurMaxY, y);
								// Only unproject into 3D world-space foot/pelvis metrics when genuine per-pixel scene depth exists;
								// the 2D translucent HDR silhouette fallback has no depth buffer and must not fabricate camera-plane foot clusters.
								if (!bUseHdrSilhouetteFallback)
								{
									const FVector WP = UnprojectVatPixel(x, y, D);
									CombinedWorldSumX += WP.X;
									CombinedWorldSumY += WP.Y;
									++CombinedWorldFgCount;
									ViewMinWorldZ = FMath::Min(ViewMinWorldZ, WP.Z);
									CombinedMinWorldZ = FMath::Min(CombinedMinWorldZ, WP.Z);
								}
							}
							if (bHasFirstVat)
							{
								const bool bFirstFg = (VState.FirstFgMask[i] != 0);
								if (bCurFg || bFirstFg)
								{
									++UnionFgCount;
									if (bCurFg != bFirstFg)
									{
										++XorPxCount;
									}
								}
								if (!bUseHdrSilhouetteFallback && bHasFirstDepth)
								{
									const float D0 = VState.FirstDepth[i].R;
									const bool bFirstD = IsValidVatFgDepth(D0);
									if (bCurFg && bFirstD)
									{
										DepthDispSumCm += FMath::Abs(D - D0);
										++DepthDispCount;
									}
									if (y >= 1 && y < VH - 1 && x >= 1 && x < VW - 1 && VState.PrevDepth.IsValidIndex(i))
									{
										const float DP = VState.PrevDepth[i].R;
										if (bCurFg && IsValidVatFgDepth(DP))
										{
											const float DL = VatAov.DepthPixels[i - 1].R;
											const float DR = VatAov.DepthPixels[i + 1].R;
											const float DU = VatAov.DepthPixels[i - VW].R;
											const float DD = VatAov.DepthPixels[i + VW].R;
											const float PL = VState.PrevDepth[i - 1].R;
											const float PR = VState.PrevDepth[i + 1].R;
											const float PU = VState.PrevDepth[i - VW].R;
											const float PD = VState.PrevDepth[i + VW].R;
											const bool bAllCurNbFg = IsValidVatFgDepth(DL) && IsValidVatFgDepth(DR) && IsValidVatFgDepth(DU) && IsValidVatFgDepth(DD);
											const float dL = bAllCurNbFg ? FMath::Abs(D - DL) : 0.0f;
											const float dR = bAllCurNbFg ? FMath::Abs(D - DR) : 0.0f;
											const float dU = bAllCurNbFg ? FMath::Abs(D - DU) : 0.0f;
											const float dD = bAllCurNbFg ? FMath::Abs(D - DD) : 0.0f;
											const bool bSmoothCur = bAllCurNbFg && dL < 5.0f && dR < 5.0f && dU < 5.0f && dD < 5.0f;
											const bool bSmoothPrev = IsValidVatFgDepth(PL) && IsValidVatFgDepth(PR) && IsValidVatFgDepth(PU) && IsValidVatFgDepth(PD) &&
												FMath::Abs(DP - PL) < 5.0f && FMath::Abs(DP - PR) < 5.0f && FMath::Abs(DP - PU) < 5.0f && FMath::Abs(DP - PD) < 5.0f;
											if (bSmoothCur && bSmoothPrev)
											{
												InteriorDepthJumpsMm.Add(FMath::Abs(D - DP) * 10.0f);
											}
											else if (bSmoothPrev && bAllCurNbFg)
											{
												const float MinNbDiffCm = FMath::Min(FMath::Min(dL, dR), FMath::Min(dU, dD));
												const float TemporalJumpMm = FMath::Abs(D - DP) * 10.0f;
												if (MinNbDiffCm > VatNbDiffFloorCm && TemporalJumpMm > VatSpikeJumpFloorMm)
												{
													PeakIsolatedSpikeJumpMm = FMath::Max(PeakIsolatedSpikeJumpMm, TemporalJumpMm);
												}
											}
										}
									}
								}
							}
						}
					}

					if (!bUseHdrSilhouetteFallback && CurFgCount > 0 && ViewMinWorldZ < 1e11)
					{
						const double VatFootBandCm = FMath::Clamp(0.12 * static_cast<double>(FixedVatSpan), 6.0, 20.0);
						for (int32 y = CurMinY; y <= CurMaxY; ++y)
						{
							for (int32 x = CurMinX; x <= CurMaxX; ++x)
							{
								const int32 Idx = y * VW + x;
								if (!CurFgMask[Idx]) continue;
								const FVector WP = UnprojectVatPixel(x, y, VatAov.DepthPixels[Idx].R);
								if (WP.Z <= ViewMinWorldZ + VatFootBandCm)
								{
									CombinedVatFootPts.Add(WP);
								}
							}
						}
					}

					const double CurCx = (CurFgCount > 0) ? (CurSumX / static_cast<double>(CurFgCount)) : 0.0;
					const double CurCy = (CurFgCount > 0) ? (CurSumY / static_cast<double>(CurFgCount)) : 0.0;
					const double CurHalfLeft = (CurFgCount > 0) ? FMath::Max(0.0, CurCx - static_cast<double>(CurMinX)) : 0.0;
					const double CurHalfRight = (CurFgCount > 0) ? FMath::Max(0.0, static_cast<double>(CurMaxX) - CurCx) : 0.0;
					const double CurHalfTop = (CurFgCount > 0) ? FMath::Max(0.0, CurCy - static_cast<double>(CurMinY)) : 0.0;
					const double CurHalfBot = (CurFgCount > 0) ? FMath::Max(0.0, static_cast<double>(CurMaxY) - CurCy) : 0.0;

					float SilhouetteSpikeExpansionMm = 0.0f;
					if (VState.PrevFgCount > 0 && CurFgCount > 0)
					{
						const double MaxExtentExpansionPx = FMath::Max(
							FMath::Max(CurHalfLeft - VState.PrevHalfLeft, CurHalfRight - VState.PrevHalfRight),
							FMath::Max(CurHalfTop - VState.PrevHalfTop, CurHalfBot - VState.PrevHalfBot));
						if (MaxExtentExpansionPx > 0.0)
						{
							SilhouetteSpikeExpansionMm = static_cast<float>(MaxExtentExpansionPx * CmPerPx * 10.0);
						}
					}
					if (!bHasFirstVat)
					{
						VState.FirstDepth = VatAov.DepthPixels;
						VState.FirstFgMask = CurFgMask;
						VState.FirstFgCount = CurFgCount;
						VState.FirstCx = CurCx;
						VState.FirstCy = CurCy;
					}
					VState.PrevFgCount = CurFgCount;
					VState.PrevHalfLeft = CurHalfLeft;
					VState.PrevHalfRight = CurHalfRight;
					VState.PrevHalfTop = CurHalfTop;
					VState.PrevHalfBot = CurHalfBot;
					VState.PrevDepth = MoveTemp(VatAov.DepthPixels);
					VState.PrevFgMask = MoveTemp(CurFgMask);

					double ViewDispCm = 0.0;
					if (bHasFirstVat)
					{
						const double DepthDispCm = (DepthDispCount > 0) ? (DepthDispSumCm / static_cast<double>(DepthDispCount)) : 0.0;
						double PlanarDispCm = 0.0;
						if (VState.FirstFgCount > 0 && CurFgCount > 0)
						{
							const double CentroidShiftCm = FMath::Sqrt(FMath::Square(CurCx - VState.FirstCx) + FMath::Square(CurCy - VState.FirstCy)) * CmPerPx;
							const double SilXorDispCm = (UnionFgCount > 0)
								? (0.25 * (static_cast<double>(XorPxCount) / FMath::Sqrt(static_cast<double>(UnionFgCount))) * CmPerPx)
								: 0.0;
							PlanarDispCm = FMath::Max(CentroidShiftCm, SilXorDispCm);
						}
						ViewDispCm = FMath::Sqrt(DepthDispCm * DepthDispCm + PlanarDispCm * PlanarDispCm);
					}

					float SmoothJumpP99Mm = 0.0f;
					if (InteriorDepthJumpsMm.Num() > 0)
					{
						InteriorDepthJumpsMm.Sort();
						SmoothJumpP99Mm = InteriorDepthJumpsMm[FMath::Clamp((InteriorDepthJumpsMm.Num() * 99) / 100, 0, InteriorDepthJumpsMm.Num() - 1)];
					}
					const float NormalizedSmoothMm = SmoothJumpP99Mm * LocalFrameNorm;
					const float OutlierExpansionMm = (SilhouetteSpikeExpansionMm > FMath::Max(MaxAllowedJumpMm, NormalizedSmoothMm * 3.0f))
						? SilhouetteSpikeExpansionMm
						: 0.0f;
					const float ViewJumpMm = FMath::Max3(NormalizedSmoothMm, PeakIsolatedSpikeJumpMm, OutlierExpansionMm);

					BestCombinedDispCm = FMath::Max(BestCombinedDispCm, ViewDispCm);
					BestEffectiveVatJumpMm = FMath::Max(BestEffectiveVatJumpMm, ViewJumpMm);
				}

				if (bCapturedAnyVatView)
				{
					FFootPairPhase VatFP;
					if (CombinedWorldFgCount > 0 && CombinedMinWorldZ < 1e11)
					{
						const FVector2D VatPelvis(
							CombinedWorldSumX / static_cast<double>(CombinedWorldFgCount),
							CombinedWorldSumY / static_cast<double>(CombinedWorldFgCount));
						if (FMath::IsFinite(VatPelvis.X) && FMath::IsFinite(VatPelvis.Y))
						{
							VatFP.PelvisXY = VatPelvis;
							VatFP.bHasPelvis = true;
						}
						ExtractTwoFootClusters(CombinedVatFootPts, VatFP.LeftPos, VatFP.bHasLeft, VatFP.RightPos, VatFP.bHasRight);
						if (VatFP.bHasLeft) GlobalFloorRefZ = FMath::Min(GlobalFloorRefZ, VatFP.LeftPos.Z);
						if (VatFP.bHasRight) GlobalFloorRefZ = FMath::Min(GlobalFloorRefZ, VatFP.RightPos.Z);
					}

					FLocomotionPhaseSample Sample;
					Sample.TimeSec = PlaybackTimeSec;
					Sample.MeanVertexDisplacementCm = static_cast<float>(BestCombinedDispCm);
					Sample.MaxVertexJumpMm = BestEffectiveVatJumpMm;
					Sample.MinFootZCm = (CombinedWorldFgCount > 0 && CombinedMinWorldZ < 1e11) ? static_cast<float>(CombinedMinWorldZ) : (B.IsValid ? static_cast<float>(B.Min.Z) : 0.0f);
					Sample.FootHorizontalSlideCmPerSec = 0.0f;
					Report.PeakMeanDisplacementCm = FMath::Max(Report.PeakMeanDisplacementCm, Sample.MeanVertexDisplacementCm);
					Report.PeakVertexJumpMm = FMath::Max(Report.PeakVertexJumpMm, Sample.MaxVertexJumpMm);
					Report.PhaseSamples.Add(Sample);
					FootPhases.Add(VatFP);
					// Clear mesh-geometry PrevPositions so a later fallback phase never diffs against stale vertices!
					PrevPositions.Reset();
					PrevActiveLod = INDEX_NONE;
					bHasPrevMeshMinZ = false;
					PrevValidTimeSec = PlaybackTimeSec;
					continue;
				}
			}
			if (Geom.WorldPositions.Num() == 0)
			{
				if (!ExtractActualWorldGeometryForPrimitive(TargetComponent, Geom) || Geom.WorldPositions.Num() == 0)
				{
					continue;
				}
			}
			Report.bUsedHardwareRhi = Report.bUsedHardwareRhi || Geom.bReadFromGpuVram;

			const bool bSameTopologyAsFirst = (FirstPositions.Num() == 0) ||
				(Geom.ActiveLOD == FirstActiveLod && Geom.WorldPositions.Num() == FirstPositions.Num());
			if (FirstPositions.Num() == 0)
			{
				FirstActiveLod = Geom.ActiveLOD;
				FirstPositions = Geom.WorldPositions;
				// Sample up to 6000 rest triangle edges to detect genuine skinning/VAT tear explosions (frame-step invariant!)
				const int32 NumTris = Geom.Indices.Num() / 3;
				const int32 TriStride = FMath::Max(1, NumTris / 2000);
				SampledRestEdges.Reserve(FMath::Min(NumTris * 3, 6000));
				for (int32 t = 0; t < NumTris; t += TriStride)
				{
					const int32 I0 = static_cast<int32>(Geom.Indices[t * 3 + 0]);
					const int32 I1 = static_cast<int32>(Geom.Indices[t * 3 + 1]);
					const int32 I2 = static_cast<int32>(Geom.Indices[t * 3 + 2]);
					if (!FirstPositions.IsValidIndex(I0) || !FirstPositions.IsValidIndex(I1) || !FirstPositions.IsValidIndex(I2)) continue;
					if ((Geom.ValidSectionVertexMask.IsValidIndex(I0) && !Geom.ValidSectionVertexMask[I0]) ||
						(Geom.ValidSectionVertexMask.IsValidIndex(I1) && !Geom.ValidSectionVertexMask[I1]) ||
						(Geom.ValidSectionVertexMask.IsValidIndex(I2) && !Geom.ValidSectionVertexMask[I2])) continue;
					if (FirstPositions[I0].ContainsNaN() || FirstPositions[I1].ContainsNaN() || FirstPositions[I2].ContainsNaN())
					{
						bDetectedNonFiniteVertex = true;
						continue;
					}
					const float L01 = static_cast<float>(FVector::Dist(FirstPositions[I0], FirstPositions[I1]));
					const float L12 = static_cast<float>(FVector::Dist(FirstPositions[I1], FirstPositions[I2]));
					const float L20 = static_cast<float>(FVector::Dist(FirstPositions[I2], FirstPositions[I0]));
					if (FMath::IsFinite(L01) && L01 > 0.2f) SampledRestEdges.Add({ I0, I1, L01 });
					if (FMath::IsFinite(L12) && L12 > 0.2f) SampledRestEdges.Add({ I1, I2, L12 });
					if (FMath::IsFinite(L20) && L20 > 0.2f) SampledRestEdges.Add({ I2, I0, L20 });
				}
			}
			else if (bSameTopologyAsFirst && SampledRestEdges.Num() > 0)
			{
				for (const FRestEdge& E : SampledRestEdges)
				{
					if (Geom.WorldPositions.IsValidIndex(E.A) && Geom.WorldPositions.IsValidIndex(E.B))
					{
						if ((Geom.ValidSectionVertexMask.IsValidIndex(E.A) && !Geom.ValidSectionVertexMask[E.A]) ||
							(Geom.ValidSectionVertexMask.IsValidIndex(E.B) && !Geom.ValidSectionVertexMask[E.B])) continue;
						const FVector& PA = Geom.WorldPositions[E.A];
						const FVector& PB = Geom.WorldPositions[E.B];
						if (PA.ContainsNaN() || PB.ContainsNaN())
						{
							bDetectedNonFiniteVertex = true;
							break;
						}
						const float CurLen = static_cast<float>(FVector::Dist(PA, PB));
						if (!FMath::IsFinite(CurLen) || (CurLen > E.RestLenCm * 4.5f && (CurLen - E.RestLenCm) > 8.0f))
						{
							bDetectedEdgeTearExplosion = true;
							break;
						}
					}
				}
			}

			// Compute mean displacement vs phase 0 and max frame-to-frame jump (valid finite vertices only!).
			// Require matching ActiveLOD in addition to vertex count so LOD transitions with equal vertex counts never alias.
			const bool bSameAsPrev = (PrevActiveLod == Geom.ActiveLOD && PrevPositions.Num() == Geom.WorldPositions.Num());
			double DispSumCm = 0.0;
			int32 DispCount = 0;
			double MaxJumpMm = 0.0;
			double MinZ = 1e12;
			int32 ValidVertCount = 0;
			for (int32 i = 0; i < Geom.WorldPositions.Num(); ++i)
			{
				if (Geom.ValidSectionVertexMask.IsValidIndex(i) && !Geom.ValidSectionVertexMask[i]) continue;
				const FVector& Cur = Geom.WorldPositions[i];
				if (Cur.ContainsNaN() || !FMath::IsFinite(Cur.X) || !FMath::IsFinite(Cur.Y) || !FMath::IsFinite(Cur.Z))
				{
					bDetectedNonFiniteVertex = true;
					continue;
				}
				MinZ = FMath::Min(MinZ, Cur.Z);
				++ValidVertCount;
				if (bSameTopologyAsFirst && FirstPositions.IsValidIndex(i) && !FirstPositions[i].ContainsNaN())
				{
					const double D = FVector::Dist(Cur, FirstPositions[i]);
					if (FMath::IsFinite(D))
					{
						DispSumCm += D;
						++DispCount;
					}
				}
				if (bSameTopologyAsFirst && bSameAsPrev && PrevPositions.IsValidIndex(i) && !PrevPositions[i].ContainsNaN())
				{
					const double JumpMm = FVector::Dist(Cur, PrevPositions[i]) * 10.0;
					if (FMath::IsFinite(JumpMm))
					{
						MaxJumpMm = FMath::Max(MaxJumpMm, JumpMm);
					}
					else
					{
						bDetectedNonFiniteVertex = true;
					}
				}
			}

			FTransform RootMotionOrigCompToWorld = FTransform::Identity;
			FTransform RootMotionNewCompToWorld = FTransform::Identity;
			bool bApplyPhaseRootMotion = false;
			if ((bCompensateRootMotion || bHasAnimBpRootMotion) && WeakSkelComp.IsValid())
			{
				const FTransform RootMotionCS = (bCompensateRootMotion && OptionalAnimationAsset)
					? RootMotionAnimSeq->ExtractRootMotionFromRange(0.0, static_cast<double>(T), FAnimExtractContext())
					: AccumulatedLiveRootMotion.GetRootMotionTransform();
				if (!RootMotionCS.ContainsNaN())
				{
					RootMotionOrigCompToWorld = SkelComp->GetComponentTransform();
					RootMotionNewCompToWorld = RootMotionCS * RootMotionOrigCompToWorld;
					bApplyPhaseRootMotion = true;
				}
			}

			FFootPairPhase FP;
			if (WeakSkelComp.IsValid() && PelvisBone != NAME_None)
			{
				const FTransform EvalCompToWorld = bApplyPhaseRootMotion ? RootMotionNewCompToWorld : SkelComp->GetComponentTransform();
				const int32 PelvisIdx = SkelComp->GetBoneIndex(PelvisBone);
				if (PelvisIdx != INDEX_NONE && PelvisIdx < SkelComp->GetNumComponentSpaceTransforms())
				{
					const FVector PPos = SkelComp->GetBoneTransform(PelvisIdx, EvalCompToWorld).GetLocation();
					if (!PPos.ContainsNaN() && FMath::IsFinite(PPos.X) && FMath::IsFinite(PPos.Y))
					{
						FP.PelvisXY = FVector2D(PPos.X, PPos.Y);
						FP.bHasPelvis = true;
					}
				}
			}
			if (!FP.bHasPelvis && ValidVertCount > 0)
			{
				FVector2D SumXY = FVector2D::ZeroVector;
				int32 CntXY = 0;
				for (int32 i = 0; i < Geom.WorldPositions.Num(); ++i)
				{
					if (Geom.ValidSectionVertexMask.IsValidIndex(i) && !Geom.ValidSectionVertexMask[i]) continue;
					const FVector& Cur = Geom.WorldPositions[i];
					if (!Cur.ContainsNaN() && FMath::IsFinite(Cur.X) && FMath::IsFinite(Cur.Y))
					{
						SumXY += FVector2D(Cur.X, Cur.Y);
						++CntXY;
					}
				}
				if (CntXY > 0)
				{
					FP.PelvisXY = SumXY / static_cast<double>(CntXY);
					FP.bHasPelvis = true;
				}
			}
			if (Report.bUsedSkeletalFootBones && WeakSkelComp.IsValid())
			{
				const FTransform EvalCompToWorld = bApplyPhaseRootMotion ? RootMotionNewCompToWorld : SkelComp->GetComponentTransform();
				const int32 LeftBoneIdx = (LeftFootBone != NAME_None) ? SkelComp->GetBoneIndex(LeftFootBone) : INDEX_NONE;
				if (LeftBoneIdx != INDEX_NONE && LeftBoneIdx < SkelComp->GetNumComponentSpaceTransforms())
				{
					// Use GetBoneTransform(BoneIdx, Transform) instead of GetBoneLocation(..., ComponentSpace) which
					// indexes ComponentSpaceTransforms without AreBoneTransformsValid()/bounds guards (SkinnedMeshComponent.cpp:3977).
					const FVector LeftPos = SkelComp->GetBoneTransform(LeftBoneIdx, EvalCompToWorld).GetLocation();
					if (!LeftPos.ContainsNaN())
					{
						FP.LeftPos = LeftPos;
						FP.bHasLeft = true;
						GlobalFloorRefZ = FMath::Min(GlobalFloorRefZ, FP.LeftPos.Z);
					}
				}
				const int32 RightBoneIdx = (RightFootBone != NAME_None) ? SkelComp->GetBoneIndex(RightFootBone) : INDEX_NONE;
				if (RightBoneIdx != INDEX_NONE && RightBoneIdx < SkelComp->GetNumComponentSpaceTransforms())
				{
					const FVector RightPos = SkelComp->GetBoneTransform(RightBoneIdx, EvalCompToWorld).GetLocation();
					if (!RightPos.ContainsNaN())
					{
						FP.RightPos = RightPos;
						FP.bHasRight = true;
						GlobalFloorRefZ = FMath::Min(GlobalFloorRefZ, FP.RightPos.Z);
					}
				}
			}
			else if (ValidVertCount > 0)
			{
				// Facing-axis-invariant 2-cluster spatial foot tracking on lowest-4cm footprint vertices,
				// paired with exact vertex-index lookup into PrevPositions whenever mesh topology is constant
				// so opposite-foot handovers (forward, marching, or sideways strafe) never alias across feet!
				TArray<FVector> LowFootPts;
				TArray<int32> LowFootVertIndices;
				for (int32 i = 0; i < Geom.WorldPositions.Num(); ++i)
				{
					if (Geom.ValidSectionVertexMask.IsValidIndex(i) && !Geom.ValidSectionVertexMask[i]) continue;
					const FVector& Cur = Geom.WorldPositions[i];
					if (Cur.ContainsNaN() || !FMath::IsFinite(Cur.X) || !FMath::IsFinite(Cur.Y) || !FMath::IsFinite(Cur.Z)) continue;
					if (Cur.Z <= MinZ + 4.0)
					{
						LowFootPts.Add(Cur);
						LowFootVertIndices.Add(i);
					}
				}
				FVector ClusterA = FVector::ZeroVector, ClusterB = FVector::ZeroVector;
				bool bHasA = false, bHasB = false;
				TArray<int32> LocalIdxA, LocalIdxB;
				ExtractTwoFootClusters(LowFootPts, ClusterA, bHasA, ClusterB, bHasB, &LocalIdxA, &LocalIdxB);
				const bool bCanTrackExactMeshContact = bSameAsPrev && bHasPrevMeshMinZ && (PrevPositions.Num() == Geom.WorldPositions.Num());
				FP.bUsedExactMeshContactTracking = bCanTrackExactMeshContact;
				// Compute exact displacement ONLY over vertices that remained inside the lowest-4cm ground-contact band
				// on BOTH phase p-1 and phase p: this rejects opposite-foot handovers (forward, marching, or strafing)
				// cleanly AND prevents rolling-contact centroid shifts (heel-to-toe) from inventing or masking foot slide.
				auto ComputeSharedGroundContact = [&](const TArray<int32>& LocalIndices, FVector& OutCurShared, FVector& OutPrevShared) -> bool
				{
					if (!bCanTrackExactMeshContact || LocalIndices.IsEmpty())
					{
						return false;
					}
					FVector SumCur = FVector::ZeroVector;
					FVector SumPrev = FVector::ZeroVector;
					int32 SharedCnt = 0;
					const double PrevLowBandZ = PrevMeshMinZ + 4.0;
					for (int32 li : LocalIndices)
					{
						if (!LowFootVertIndices.IsValidIndex(li)) continue;
						const int32 VIdx = LowFootVertIndices[li];
						if (!PrevPositions.IsValidIndex(VIdx) || !Geom.WorldPositions.IsValidIndex(VIdx)) continue;
						const FVector& PP = PrevPositions[VIdx];
						const FVector& CP = Geom.WorldPositions[VIdx];
						if (!PP.ContainsNaN() && FMath::IsFinite(PP.X) && FMath::IsFinite(PP.Y) && FMath::IsFinite(PP.Z) &&
							!CP.ContainsNaN() && FMath::IsFinite(CP.X) && FMath::IsFinite(CP.Y) && FMath::IsFinite(CP.Z) &&
							PP.Z <= PrevLowBandZ)
						{
							SumCur += CP;
							SumPrev += PP;
							++SharedCnt;
						}
					}
					if (SharedCnt <= 0) return false;
					FVector AvgCur = SumCur / static_cast<double>(SharedCnt);
					FVector AvgPrev = SumPrev / static_cast<double>(SharedCnt);
					if (bApplyPhaseRootMotion)
					{
						AvgCur = RootMotionNewCompToWorld.TransformPosition(RootMotionOrigCompToWorld.InverseTransformPosition(AvgCur));
					}
					if (bPrevPhaseAppliedRootMotion)
					{
						AvgPrev = PrevPhaseRootMotionNew.TransformPosition(PrevPhaseRootMotionOrig.InverseTransformPosition(AvgPrev));
					}
					if (AvgCur.ContainsNaN() || AvgPrev.ContainsNaN()) return false;
					OutCurShared = AvgCur;
					OutPrevShared = AvgPrev;
					return true;
				};
				if (bHasA)
				{
					if (bApplyPhaseRootMotion)
					{
						ClusterA = RootMotionNewCompToWorld.TransformPosition(RootMotionOrigCompToWorld.InverseTransformPosition(ClusterA));
					}
					if (!ClusterA.ContainsNaN())
					{
						FP.LeftPos = ClusterA;
						FP.bHasLeft = true;
						GlobalFloorRefZ = FMath::Min(GlobalFloorRefZ, FP.LeftPos.Z);
						FP.bHasLeftSharedContact = ComputeSharedGroundContact(LocalIdxA, FP.LeftSharedCurPos, FP.LeftSharedPrevPos);
					}
				}
				if (bHasB)
				{
					if (bApplyPhaseRootMotion)
					{
						ClusterB = RootMotionNewCompToWorld.TransformPosition(RootMotionOrigCompToWorld.InverseTransformPosition(ClusterB));
					}
					if (!ClusterB.ContainsNaN())
					{
						FP.RightPos = ClusterB;
						FP.bHasRight = true;
						GlobalFloorRefZ = FMath::Min(GlobalFloorRefZ, FP.RightPos.Z);
						FP.bHasRightSharedContact = ComputeSharedGroundContact(LocalIdxB, FP.RightSharedCurPos, FP.RightSharedPrevPos);
					}
				}
			}
			FootPhases.Add(FP);

			const float ActualDt = (PrevValidTimeSec >= 0.0f) ? FMath::Max(PlaybackTimeSec - PrevValidTimeSec, 1.0f / 60.0f) : FMath::Max(StepSec / ExplicitAnimEffRate, 1.0f / 60.0f);
			const float LocalFrameNorm = FMath::Min(1.0f, (1.0f / 30.0f) / ActualDt);

			FLocomotionPhaseSample Sample;
			Sample.TimeSec = PlaybackTimeSec;
			Sample.MeanVertexDisplacementCm = (DispCount > 0) ? static_cast<float>(DispSumCm / static_cast<double>(DispCount)) : 0.0f;
			Sample.MaxVertexJumpMm = static_cast<float>(MaxJumpMm) * LocalFrameNorm;
			Sample.MinFootZCm = (ValidVertCount > 0) ? static_cast<float>(MinZ) : 0.0f;
			Sample.FootHorizontalSlideCmPerSec = 0.0f;

			Report.PeakMeanDisplacementCm = FMath::Max(Report.PeakMeanDisplacementCm, Sample.MeanVertexDisplacementCm);
			Report.PeakVertexJumpMm = FMath::Max(Report.PeakVertexJumpMm, Sample.MaxVertexJumpMm);
			Report.PhaseSamples.Add(Sample);

			PrevPositions = MoveTemp(Geom.WorldPositions);
			PrevActiveLod = Geom.ActiveLOD;
			PrevMeshMinZ = MinZ;
			bHasPrevMeshMinZ = (ValidVertCount > 0 && FMath::IsFinite(MinZ) && MinZ < 1e11);
			PrevPhaseRootMotionOrig = RootMotionOrigCompToWorld;
			PrevPhaseRootMotionNew = RootMotionNewCompToWorld;
			bPrevPhaseAppliedRootMotion = bApplyPhaseRootMotion;
			PrevValidTimeSec = PlaybackTimeSec;
		}

		// Measure per-foot planted horizontal skate speed using actual elapsed phase Dt.
		// On standard in-place skeletal locomotion cycles (!bCompensateRootMotion && !bHasAnimBpRootMotion),
		// planted feet sweep smoothly backward at the constant virtual treadmill velocity V_belt while the pelvis
		// remains stationary; evaluate residual non-uniform slip ||V_k - V_belt|| so clean in-place walks pass
		// while erratic foot skate, mid-stance pops, rigid whole-character sliding, and root-motion skate all fail!
		struct FPlantedIntervalVel
		{
			int32 PhaseIndex = 0;
			FVector2D VelCmPerSec = FVector2D::ZeroVector;
		};
		TArray<FPlantedIntervalVel> PlantedIntervals;
		const double PlantBandZ = GlobalFloorRefZ + 3.0;
		// Schmitt-trigger lift threshold above PlantBandZ (3 cm hysteresis) so minor sole-centroid Z jitter
		// around PlantBandZ never triggers a false touchdown reset and wipes stance/strike history.
		const double AirborneLiftZ = PlantBandZ + 3.0;
		// Persistent 2-cluster track memory for unlabeled GPU-VAT pixel mode (where vertices lack indices),
		// storing both current footprint position (TrackRelXY) and per-track strike-onset spot (TrackStrikeRelXY).
		FVector2D TrackXY[2] = { FVector2D::ZeroVector, FVector2D::ZeroVector };
		FVector2D TrackRelXY[2] = { FVector2D::ZeroVector, FVector2D::ZeroVector };
		FVector2D TrackStrikeRelXY[2] = { FVector2D::ZeroVector, FVector2D::ZeroVector };
		FVector2D PrevTrackRelVel[2] = { FVector2D::ZeroVector, FVector2D::ZeroVector };
		double TrackStanceDurationSec[2] = { 0.0, 0.0 };
		bool bTrackValid[2] = { false, false };
		bool bTrackAirborne[2] = { false, false };
		bool bTrackRelValid[2] = { false, false };
		bool bTrackStrikeRelValid[2] = { false, false };
		bool bHasPrevTrackRelVel[2] = { false, false };
		int32 PrevSingleTrackIdx = INDEX_NONE;
		auto ResetAllTracks = [&]()
		{
			PrevSingleTrackIdx = INDEX_NONE;
			for (int32 i = 0; i < 2; ++i)
			{
				bTrackValid[i] = false;
				bTrackAirborne[i] = false;
				bTrackRelValid[i] = false;
				bTrackStrikeRelValid[i] = false;
				PrevTrackRelVel[i] = FVector2D::ZeroVector;
				bHasPrevTrackRelVel[i] = false;
				TrackStanceDurationSec[i] = 0.0;
			}
		};
		auto SeedTracksFromPhase = [&](const FFootPairPhase& FP)
		{
			ResetAllTracks();
			TArray<FVector, TInlineAllocator<2>> Pts;
			if (FP.bHasLeft) Pts.Add(FP.LeftPos);
			if (FP.bHasRight) Pts.Add(FP.RightPos);
			for (int32 i = 0; i < Pts.Num(); ++i)
			{
				TrackXY[i] = FVector2D(Pts[i].X, Pts[i].Y);
				bTrackValid[i] = true;
				bTrackAirborne[i] = (Pts[i].Z > PlantBandZ);
				if (FP.bHasPelvis)
				{
					TrackRelXY[i] = TrackXY[i] - FP.PelvisXY;
					bTrackRelValid[i] = true;
					if (!bTrackAirborne[i])
					{
						TrackStrikeRelXY[i] = TrackRelXY[i];
						bTrackStrikeRelValid[i] = true;
					}
				}
			}
			if (Pts.Num() == 1)
			{
				PrevSingleTrackIdx = 0;
			}
		};
		if (!Report.bUsedSkeletalFootBones && FootPhases.Num() > 0)
		{
			SeedTracksFromPhase(FootPhases[0]);
		}
		for (int32 p = 1; p < FootPhases.Num() && p < Report.PhaseSamples.Num(); ++p)
		{
			const float PhaseDt = Report.PhaseSamples[p].TimeSec - Report.PhaseSamples[p - 1].TimeSec;
			if (PhaseDt <= 1e-4f)
			{
				if (!Report.bUsedSkeletalFootBones)
				{
					SeedTracksFromPhase(FootPhases[p]);
				}
				continue;
			}
			const double InvDt = 1.0 / static_cast<double>(PhaseDt);
			const FFootPairPhase& PrevFP = FootPhases[p - 1];
			const FFootPairPhase& CurFP = FootPhases[p];
			if (Report.bUsedSkeletalFootBones)
			{
				if (PrevFP.bHasLeft && CurFP.bHasLeft && PrevFP.LeftPos.Z <= PlantBandZ && CurFP.LeftPos.Z <= PlantBandZ)
				{
					const FVector2D V = (FVector2D(CurFP.LeftPos.X, CurFP.LeftPos.Y) - FVector2D(PrevFP.LeftPos.X, PrevFP.LeftPos.Y)) * InvDt;
					PlantedIntervals.Add({ p, V });
				}
				if (PrevFP.bHasRight && CurFP.bHasRight && PrevFP.RightPos.Z <= PlantBandZ && CurFP.RightPos.Z <= PlantBandZ)
				{
					const FVector2D V = (FVector2D(CurFP.RightPos.X, CurFP.RightPos.Y) - FVector2D(PrevFP.RightPos.X, PrevFP.RightPos.Y)) * InvDt;
					PlantedIntervals.Add({ p, V });
				}
			}
			else if (CurFP.bUsedExactMeshContactTracking)
			{
				// Constant-topology unlabeled mesh/custom-rig mode: measure horizontal slide strictly across the
				// exact same vertex subset that remained within the ground-contact band on BOTH p-1 and p.
				if (CurFP.bHasLeftSharedContact &&
					CurFP.LeftSharedCurPos.Z <= PlantBandZ && CurFP.LeftSharedPrevPos.Z <= PlantBandZ)
				{
					const FVector2D V = (FVector2D(CurFP.LeftSharedCurPos.X, CurFP.LeftSharedCurPos.Y) -
						FVector2D(CurFP.LeftSharedPrevPos.X, CurFP.LeftSharedPrevPos.Y)) * InvDt;
					PlantedIntervals.Add({ p, V });
				}
				if (CurFP.bHasRightSharedContact &&
					CurFP.RightSharedCurPos.Z <= PlantBandZ && CurFP.RightSharedPrevPos.Z <= PlantBandZ)
				{
					const FVector2D V = (FVector2D(CurFP.RightSharedCurPos.X, CurFP.RightSharedCurPos.Y) -
						FVector2D(CurFP.RightSharedPrevPos.X, CurFP.RightSharedPrevPos.Y)) * InvDt;
					PlantedIntervals.Add({ p, V });
				}
				// Keep fallback 2-cluster track memory (including bTrackAirborne) freshly seeded from CurFP so
				// any subsequent LOD/topology fallback never resumes with stale state from an earlier phase.
				SeedTracksFromPhase(CurFP);
			}
			else
			{
				// Unlabeled 2-cluster footprint mode (GPU Depth VAT / LOD-transition fallback): establish temporal
				// cluster identity across ALL extracted clusters BEFORE filtering by PlantBandZ.
				TArray<FVector, TInlineAllocator<2>> PrevAll;
				TArray<FVector, TInlineAllocator<2>> CurAll;
				if (PrevFP.bHasLeft) PrevAll.Add(PrevFP.LeftPos);
				if (PrevFP.bHasRight) PrevAll.Add(PrevFP.RightPos);
				if (CurFP.bHasLeft) CurAll.Add(CurFP.LeftPos);
				if (CurFP.bHasRight) CurAll.Add(CurFP.RightPos);

				auto ToXY = [](const FVector& V) { return FVector2D(V.X, V.Y); };
				auto UpdateTrackState = [&](int32 TIdx, const FVector& NewPos, bool bRecordRelStepFromPrev, bool bRecordStrikeOnset)
				{
					const FVector2D NewXY(NewPos.X, NewPos.Y);
					// Hysteresis-filtered airborne/touchdown state: only reset stance/strike history after a genuine
					// swing lift above AirborneLiftZ followed by return <= PlantBandZ (or explicit new-foot strike).
					const bool bWasContinuousTrack = bTrackValid[TIdx] && !bRecordStrikeOnset;
					const bool bWasAirborne = bWasContinuousTrack && bTrackAirborne[TIdx];
					const bool bNowAirborne = bWasContinuousTrack
						? (bTrackAirborne[TIdx] ? (NewPos.Z > PlantBandZ) : (NewPos.Z > AirborneLiftZ))
						: (NewPos.Z > PlantBandZ);
					const bool bLandedFromAir = bWasAirborne && !bNowAirborne;
					bTrackAirborne[TIdx] = bNowAirborne;
					TrackXY[TIdx] = NewXY;
					bTrackValid[TIdx] = true;
					if (CurFP.bHasPelvis)
					{
						const FVector2D NewRel = NewXY - CurFP.PelvisXY;
						if (bNowAirborne)
						{
							// While genuinely lifted into swing, keep TrackRelXY synced for spatial matching and
							// preserve any prior ground TrackStrikeRelXY (for opposite-foot handover), while clearing
							// stance velocity/duration so swing motion never masquerades as planted stance drift.
							PrevTrackRelVel[TIdx] = FVector2D::ZeroVector;
							bHasPrevTrackRelVel[TIdx] = false;
							TrackStanceDurationSec[TIdx] = 0.0;
							TrackRelXY[TIdx] = NewRel;
							bTrackRelValid[TIdx] = true;
						}
						else
						{
							const bool bEffectiveStrikeOnset = bRecordStrikeOnset || bLandedFromAir || !bTrackStrikeRelValid[TIdx];
							const bool bEffectiveRecordStep = bRecordRelStepFromPrev && !bLandedFromAir && bTrackRelValid[TIdx];
							if (bEffectiveRecordStep)
							{
								// Store continuous pelvis-relative velocity (cm/s, time-step invariant) with no
								// displacement threshold cliff so dense NumPhases sampling and deceleration stay exact.
								PrevTrackRelVel[TIdx] = (NewRel - TrackRelXY[TIdx]) * InvDt;
								bHasPrevTrackRelVel[TIdx] = true;
							}
							else
							{
								PrevTrackRelVel[TIdx] = FVector2D::ZeroVector;
								bHasPrevTrackRelVel[TIdx] = false;
							}
							TrackRelXY[TIdx] = NewRel;
							bTrackRelValid[TIdx] = true;
							if (bEffectiveStrikeOnset)
							{
								TrackStrikeRelXY[TIdx] = NewRel;
								bTrackStrikeRelValid[TIdx] = true;
								TrackStanceDurationSec[TIdx] = 0.0;
							}
							else if (bEffectiveRecordStep)
							{
								TrackStanceDurationSec[TIdx] += static_cast<double>(PhaseDt);
							}
						}
					}
					else
					{
						bTrackRelValid[TIdx] = false;
						bTrackStrikeRelValid[TIdx] = false;
						PrevTrackRelVel[TIdx] = FVector2D::ZeroVector;
						bHasPrevTrackRelVel[TIdx] = false;
						TrackStanceDurationSec[TIdx] = 0.0;
					}
				};

				if (PrevAll.Num() == 2 && CurAll.Num() == 2)
				{
					const FVector2D P0 = ToXY(PrevAll[0]), P1 = ToXY(PrevAll[1]);
					const FVector2D C0 = ToXY(CurAll[0]), C1 = ToXY(CurAll[1]);
					const bool bDirect = (FVector2D::Distance(P0, C0) + FVector2D::Distance(P1, C1)) <=
						(FVector2D::Distance(P0, C1) + FVector2D::Distance(P1, C0));
					const FVector& Match0 = bDirect ? CurAll[0] : CurAll[1];
					const FVector& Match1 = bDirect ? CurAll[1] : CurAll[0];
					if (PrevAll[0].Z <= PlantBandZ && Match0.Z <= PlantBandZ)
					{
						PlantedIntervals.Add({ p, (ToXY(Match0) - P0) * InvDt });
					}
					if (PrevAll[1].Z <= PlantBandZ && Match1.Z <= PlantBandZ)
					{
						PlantedIntervals.Add({ p, (ToXY(Match1) - P1) * InvDt });
					}
					// Update persistent 2-foot track memory aligned to existing tracks when initialized;
					// UpdateTrackState handles hysteresis-filtered airborne->planted touchdown resets.
					const FVector2D M0 = ToXY(Match0), M1 = ToXY(Match1);
					if (bTrackValid[0] && bTrackValid[1])
					{
						const bool bKeepTrackOrder = (FVector2D::Distance(TrackXY[0], M0) + FVector2D::Distance(TrackXY[1], M1)) <=
							(FVector2D::Distance(TrackXY[0], M1) + FVector2D::Distance(TrackXY[1], M0));
						UpdateTrackState(0, bKeepTrackOrder ? Match0 : Match1, /*bRecordRelStepFromPrev=*/true, /*bRecordStrikeOnset=*/false);
						UpdateTrackState(1, bKeepTrackOrder ? Match1 : Match0, /*bRecordRelStepFromPrev=*/true, /*bRecordStrikeOnset=*/false);
					}
					else
					{
						UpdateTrackState(0, Match0, /*bRecordRelStepFromPrev=*/false, /*bRecordStrikeOnset=*/true);
						UpdateTrackState(1, Match1, /*bRecordRelStepFromPrev=*/false, /*bRecordStrikeOnset=*/true);
					}
					PrevSingleTrackIdx = INDEX_NONE;
				}
				else if (PrevAll.Num() == 2 && CurAll.Num() == 1)
				{
					const FVector2D P0 = ToXY(PrevAll[0]), P1 = ToXY(PrevAll[1]), C0 = ToXY(CurAll[0]);
					const int32 BestPrev = (FVector2D::Distance(P0, C0) <= FVector2D::Distance(P1, C0)) ? 0 : 1;
					if (PrevAll[BestPrev].Z <= PlantBandZ && CurAll[0].Z <= PlantBandZ)
					{
						PlantedIntervals.Add({ p, (C0 - ToXY(PrevAll[BestPrev])) * InvDt });
					}
					if (bTrackValid[0] && bTrackValid[1])
					{
						const int32 TIdx = (FVector2D::Distance(TrackXY[0], C0) <= FVector2D::Distance(TrackXY[1], C0)) ? 0 : 1;
						UpdateTrackState(TIdx, CurAll[0], /*bRecordRelStepFromPrev=*/true, /*bRecordStrikeOnset=*/false);
						PrevSingleTrackIdx = TIdx;
					}
					else
					{
						UpdateTrackState(0, CurAll[0], /*bRecordRelStepFromPrev=*/false, /*bRecordStrikeOnset=*/true);
						const FVector& OtherPrev = PrevAll[1 - BestPrev];
						TrackXY[1] = ToXY(OtherPrev);
						bTrackValid[1] = true;
						bTrackAirborne[1] = (OtherPrev.Z > PlantBandZ);
						if (PrevFP.bHasPelvis)
						{
							TrackRelXY[1] = TrackXY[1] - PrevFP.PelvisXY;
							bTrackRelValid[1] = true;
							if (!bTrackAirborne[1])
							{
								TrackStrikeRelXY[1] = TrackRelXY[1];
								bTrackStrikeRelValid[1] = true;
							}
							else
							{
								bTrackStrikeRelValid[1] = false;
							}
						}
						else
						{
							bTrackRelValid[1] = false;
							bTrackStrikeRelValid[1] = false;
						}
						PrevTrackRelVel[1] = FVector2D::ZeroVector;
						bHasPrevTrackRelVel[1] = false;
						TrackStanceDurationSec[1] = 0.0;
						PrevSingleTrackIdx = 0;
					}
				}
				else if (PrevAll.Num() == 1 && CurAll.Num() == 2)
				{
					const FVector2D P0 = ToXY(PrevAll[0]), C0 = ToXY(CurAll[0]), C1 = ToXY(CurAll[1]);
					const int32 StanceTrack = (PrevSingleTrackIdx == 0 || PrevSingleTrackIdx == 1)
						? PrevSingleTrackIdx
						: ((bTrackValid[0] && bTrackValid[1])
							? ((FVector2D::Distance(TrackXY[0], P0) <= FVector2D::Distance(TrackXY[1], P0)) ? 0 : 1)
							: 0);
					int32 BestCur = (FVector2D::Distance(P0, C0) <= FVector2D::Distance(P0, C1)) ? 0 : 1;
					if (PrevFP.bHasPelvis && CurFP.bHasPelvis && bHasPrevTrackRelVel[StanceTrack])
					{
						// Predict continuing stance foot position in pelvis-relative space (time-step invariant)
						// so an in-place sliding stance foot never swaps with the newly landed opposite foot!
						const FVector2D PredStanceRel = (P0 - PrevFP.PelvisXY) + PrevTrackRelVel[StanceTrack] * static_cast<double>(PhaseDt);
						const double D0 = FVector2D::Distance(C0 - CurFP.PelvisXY, PredStanceRel);
						const double D1 = FVector2D::Distance(C1 - CurFP.PelvisXY, PredStanceRel);
						BestCur = (D0 <= D1) ? 0 : 1;
					}
					if (PrevAll[0].Z <= PlantBandZ && CurAll[BestCur].Z <= PlantBandZ)
					{
						PlantedIntervals.Add({ p, (ToXY(CurAll[BestCur]) - P0) * InvDt });
					}
					const int32 LandingTrack = 1 - StanceTrack;
					UpdateTrackState(StanceTrack, CurAll[BestCur], /*bRecordRelStepFromPrev=*/true, /*bRecordStrikeOnset=*/false);
					UpdateTrackState(LandingTrack, CurAll[1 - BestCur], /*bRecordRelStepFromPrev=*/false, /*bRecordStrikeOnset=*/true);
					PrevSingleTrackIdx = INDEX_NONE;
				}
				else if (PrevAll.Num() == 1 && CurAll.Num() == 1)
				{
					const FVector2D P0 = ToXY(PrevAll[0]), C0 = ToXY(CurAll[0]);
					bool bOppositeFootHandover = false;
					if (bTrackValid[0] && bTrackValid[1])
					{
						const int32 PrevTrack = (PrevSingleTrackIdx == 0 || PrevSingleTrackIdx == 1)
							? PrevSingleTrackIdx
							: ((FVector2D::Distance(TrackXY[0], P0) <= FVector2D::Distance(TrackXY[1], P0)) ? 0 : 1);
						const int32 OtherTrack = 1 - PrevTrack;
						const double SameDist = FVector2D::Distance(P0, C0);
						const double OtherDist = FVector2D::Distance(TrackXY[OtherTrack], C0);
						const double TrackSepWorld = FVector2D::Distance(TrackXY[PrevTrack], TrackXY[OtherTrack]);

						// Reject handover if C0 continues along PrevTrack's ongoing stance/skate motion so a coarse
						// phase step on a skating foot sliding past OtherTrack's old position is never misclassified!
						bool bContinuingSameMotion = false;
						bool bHandoverDetected = false;
						if (PrevFP.bHasPelvis && CurFP.bHasPelvis && bTrackRelValid[0] && bTrackRelValid[1])
						{
							const FVector2D PrevRel = P0 - PrevFP.PelvisXY;
							const FVector2D CurRel = C0 - CurFP.PelvisXY;
							const FVector2D RelStep = CurRel - PrevRel;
							const double RelSameDist = RelStep.Size();
							const double RelOtherDist = FVector2D::Distance(TrackRelXY[OtherTrack], CurRel);
							const double TrackSepRel = FVector2D::Distance(TrackRelXY[PrevTrack], TrackRelXY[OtherTrack]);
							// Derive stance-sweep direction from cumulative displacement since strike onset rather than a
							// single raw finite difference: immune to sub-centimeter pixel jitter under dense NumPhases
							// while cleanly capturing moving stances across both dense and coarse sampling.
							FVector2D StanceDisp = FVector2D::ZeroVector;
							double StanceDispLen = 0.0;
							bool bHasSignificantStanceMotion = false;
							if (bTrackStrikeRelValid[PrevTrack] && TrackStanceDurationSec[PrevTrack] > 1e-4)
							{
								StanceDisp = PrevRel - TrackStrikeRelXY[PrevTrack];
								StanceDispLen = StanceDisp.Size();
								const double AvgStanceSpeed = StanceDispLen / TrackStanceDurationSec[PrevTrack];
								bHasSignificantStanceMotion = (StanceDispLen >= 4.0 && AvgStanceSpeed >= 15.0);
							}
							if (bHasSignificantStanceMotion && RelSameDist > 1e-3 &&
								FVector2D::DotProduct(RelStep, StanceDisp) > 0.5 * RelSameDist * StanceDispLen)
							{
								bContinuingSameMotion = true;
							}
							if (bTrackAirborne[PrevTrack] && CurAll[0].Z <= PlantBandZ &&
								bTrackStrikeRelValid[OtherTrack] && bTrackStrikeRelValid[PrevTrack])
							{
								// Lifted-cluster recovery: if PrevTrack was airborne (including a lifted descending
								// cluster provisionally assigned to PrevTrack on an earlier frame) and CurAll[0]
								// touches down squarely on OtherTrack's strike spot — clearly far from PrevTrack's
								// own strike spot — restore identity to OtherTrack instead of overwriting PrevTrack.
								const double StrikeDist = FVector2D::Distance(CurRel, TrackStrikeRelXY[OtherTrack]);
								const double PrevStrikeDist = FVector2D::Distance(CurRel, TrackStrikeRelXY[PrevTrack]);
								if (StrikeDist <= 8.0 && PrevStrikeDist >= 8.0 && StrikeDist < 0.50 * PrevStrikeDist)
								{
									bHandoverDetected = true;
								}
							}
							if (!bHandoverDetected && !bContinuingSameMotion && RelSameDist > 8.0)
							{
								// Case 1 (Marching / stationary-footprint handover): landed tightly on OtherTrack's
								// pelvis-relative footprint (<= Min(8 cm, 50% of inter-foot spacing), never a 20+ cm miss).
								if (TrackSepRel >= 8.0 && RelOtherDist <= FMath::Min(8.0, 0.50 * TrackSepRel))
								{
									bHandoverDetected = true;
								}
								else if (bHasSignificantStanceMotion &&
									FVector2D::DotProduct(RelStep, StanceDisp) < 0.0)
								{
									// Case 2 (Striding / Strafing Left<->Right handover): reverses prior backward stance
									// sweep (toe-off -> heel-strike) AND explicitly matches OtherTrack — either landing
									// within 8 cm of OtherTrack's recorded strike-onset spot (handles collinear sideways
									// strafes as well as forward walks without blindly dropping same-foot reversals) OR
									// shifting laterally onto OtherTrack's side on forward/backward gaits (LatSep >= 6 cm).
									const double StrikeDist = bTrackStrikeRelValid[OtherTrack]
										? FVector2D::Distance(CurRel, TrackStrikeRelXY[OtherTrack])
										: 1e9;
									if (StrikeDist <= 8.0 && StrikeDist < 0.50 * RelSameDist)
									{
										bHandoverDetected = true;
									}
									else
									{
										const FVector2D StrideDir = StanceDisp / StanceDispLen;
										if (!StrideDir.IsNearlyZero())
										{
											const FVector2D LatDir(-StrideDir.Y, StrideDir.X);
											const double PrevLat = FVector2D::DotProduct(PrevRel, LatDir);
											const double OtherLat = FVector2D::DotProduct(TrackRelXY[OtherTrack], LatDir);
											const double CurLat = FVector2D::DotProduct(CurRel, LatDir);
											const double LatSep = FMath::Abs(OtherLat - PrevLat);
											if (LatSep >= 6.0 && FMath::Abs(CurLat - OtherLat) <= 0.45 * LatSep)
											{
												bHandoverDetected = true;
											}
										}
									}
								}
							}
						}
						else if (SameDist > 8.0 && TrackSepWorld >= 8.0 && OtherDist <= FMath::Min(8.0, 0.50 * TrackSepWorld))
						{
							bHandoverDetected = true;
						}

						if (bHandoverDetected)
						{
							bOppositeFootHandover = true;
							UpdateTrackState(OtherTrack, CurAll[0], /*bRecordRelStepFromPrev=*/false, /*bRecordStrikeOnset=*/true);
							PrevSingleTrackIdx = OtherTrack;
						}
						else
						{
							UpdateTrackState(PrevTrack, CurAll[0], /*bRecordRelStepFromPrev=*/true, /*bRecordStrikeOnset=*/false);
							PrevSingleTrackIdx = PrevTrack;
						}
					}
					else
					{
						const bool bHadTrack0 = bTrackValid[0];
						UpdateTrackState(0, CurAll[0], /*bRecordRelStepFromPrev=*/bHadTrack0, /*bRecordStrikeOnset=*/!bHadTrack0);
						PrevSingleTrackIdx = 0;
					}
					if (!bOppositeFootHandover && PrevAll[0].Z <= PlantBandZ && CurAll[0].Z <= PlantBandZ)
					{
						PlantedIntervals.Add({ p, (C0 - P0) * InvDt });
					}
				}
				else
				{
					// Airborne / empty cluster gap: invalidate all pre-gap track memory so landing never aliases
					// stale foot IDs or synthesizes bogus jump-gap velocities, then seed any landing cluster(s).
					SeedTracksFromPhase(CurFP);
				}
			}
		}

		bool bApplyInPlaceTreadmillBelt = false;
		FVector2D TreadmillBeltVel = FVector2D::ZeroVector;
		// Require >= 3 planted intervals before fitting a virtual treadmill belt so a 2-sample pair
		// (e.g. 0 cm/s + 85 cm/s skate) can never average to 42.5 cm/s and mask real foot skate!
		if (SkelComp != nullptr && !bCompensateRootMotion && !bHasAnimBpRootMotion && PlantedIntervals.Num() >= 3)
		{
			TArray<double> VxList;
			TArray<double> VyList;
			TArray<double> PelvisVxList;
			TArray<double> PelvisVyList;
			VxList.Reserve(PlantedIntervals.Num());
			VyList.Reserve(PlantedIntervals.Num());
			PelvisVxList.Reserve(PlantedIntervals.Num());
			PelvisVyList.Reserve(PlantedIntervals.Num());
			for (const FPlantedIntervalVel& Iv : PlantedIntervals)
			{
				if (FMath::IsFinite(Iv.VelCmPerSec.X) && FMath::IsFinite(Iv.VelCmPerSec.Y))
				{
					VxList.Add(Iv.VelCmPerSec.X);
					VyList.Add(Iv.VelCmPerSec.Y);
					const int32 PIdx = Iv.PhaseIndex;
					if (PIdx >= 1 && FootPhases.IsValidIndex(PIdx) && FootPhases.IsValidIndex(PIdx - 1) &&
						FootPhases[PIdx].bHasPelvis && FootPhases[PIdx - 1].bHasPelvis &&
						Report.PhaseSamples.IsValidIndex(PIdx) && Report.PhaseSamples.IsValidIndex(PIdx - 1))
					{
						const double IvDt = static_cast<double>(Report.PhaseSamples[PIdx].TimeSec - Report.PhaseSamples[PIdx - 1].TimeSec);
						if (IvDt > 1e-4)
						{
							const FVector2D PVel = (FootPhases[PIdx].PelvisXY - FootPhases[PIdx - 1].PelvisXY) / IvDt;
							if (FMath::IsFinite(PVel.X) && FMath::IsFinite(PVel.Y))
							{
								PelvisVxList.Add(PVel.X);
								PelvisVyList.Add(PVel.Y);
							}
						}
					}
				}
			}
			if (VxList.Num() >= 3 && VyList.Num() >= 3)
			{
				auto ComputeMedian = [](TArray<double>& Vals) -> double
				{
					Vals.Sort();
					const int32 N = Vals.Num();
					return (N % 2 == 1) ? Vals[N / 2] : 0.5 * (Vals[N / 2 - 1] + Vals[N / 2]);
				};
				TreadmillBeltVel = FVector2D(ComputeMedian(VxList), ComputeMedian(VyList));

				// Reject translating characters (including backward/lateral foot skate where Dot(Belt, Pelvis) <= 0)
				// AND rigid whole-character sliding by requiring a genuinely stationary pelvis across the exact same
				// planted stance intervals before applying virtual treadmill subtraction.
				const bool bHasPelvisSamples = (PelvisVxList.Num() > 0 && PelvisVyList.Num() > 0);
				FVector2D StancePelvisVel = FVector2D::ZeroVector;
				if (bHasPelvisSamples)
				{
					StancePelvisVel = FVector2D(ComputeMedian(PelvisVxList), ComputeMedian(PelvisVyList));
				}
				const double BeltSq = TreadmillBeltVel.SizeSquared();
				const double BeltLen = FMath::Sqrt(BeltSq);
				// Compute net clip-wide pelvis drift so translating walks can never masquerade as in-place treadmill cycles
				// even when severe backward/lateral foot skate yields a large BeltLen.
				double NetPelvisSpeed = 0.0;
				bool bHasNetPelvis = false;
				int32 FirstPelvisIdx = INDEX_NONE;
				int32 LastPelvisIdx = INDEX_NONE;
				for (int32 pi = 0; pi < FootPhases.Num() && pi < Report.PhaseSamples.Num(); ++pi)
				{
					if (FootPhases[pi].bHasPelvis && FMath::IsFinite(FootPhases[pi].PelvisXY.X) && FMath::IsFinite(FootPhases[pi].PelvisXY.Y))
					{
						if (FirstPelvisIdx == INDEX_NONE) FirstPelvisIdx = pi;
						LastPelvisIdx = pi;
					}
				}
				if (FirstPelvisIdx != INDEX_NONE && LastPelvisIdx > FirstPelvisIdx)
				{
					const double NetDt = static_cast<double>(Report.PhaseSamples[LastPelvisIdx].TimeSec - Report.PhaseSamples[FirstPelvisIdx].TimeSec);
					if (NetDt > 1e-4)
					{
						NetPelvisSpeed = FVector2D::Distance(FootPhases[LastPelvisIdx].PelvisXY, FootPhases[FirstPelvisIdx].PelvisXY) / NetDt;
						bHasNetPelvis = FMath::IsFinite(NetPelvisSpeed);
					}
				}
				const bool bPelvisStationary = bHasPelvisSamples &&
					(StancePelvisVel.Size() <= FMath::Min(30.0, FMath::Max(15.0, 0.20 * BeltLen))) &&
					(!bHasNetPelvis || NetPelvisSpeed <= 25.0);
				const bool bWholeCharacterSliding = (BeltSq > 1.0) && (FVector2D::DotProduct(TreadmillBeltVel, StancePelvisVel) > 0.5 * BeltSq);
				bApplyInPlaceTreadmillBelt = bPelvisStationary && !bWholeCharacterSliding;
			}
		}

		for (const FPlantedIntervalVel& Iv : PlantedIntervals)
		{
			const FVector2D EffVel = bApplyInPlaceTreadmillBelt ? (Iv.VelCmPerSec - TreadmillBeltVel) : Iv.VelCmPerSec;
			const float SlideSpeed = static_cast<float>(EffVel.Size());
			if (Report.PhaseSamples.IsValidIndex(Iv.PhaseIndex))
			{
				Report.PhaseSamples[Iv.PhaseIndex].FootHorizontalSlideCmPerSec = FMath::Max(Report.PhaseSamples[Iv.PhaseIndex].FootHorizontalSlideCmPerSec, SlideSpeed);
			}
			Report.PeakFootSlideCmPerSec = FMath::Max(Report.PeakFootSlideCmPerSec, SlideSpeed);
		}

		// SkelComp animation state is restored cleanly via ON_SCOPE_EXIT above.

		Report.EvaluatedPhaseCount = Report.PhaseSamples.Num();
		Report.bDetectedFrozenMotion = (Report.EvaluatedPhaseCount < 2 || !FMath::IsFinite(Report.PeakMeanDisplacementCm) || Report.PeakMeanDisplacementCm < MinExpectedMotionCm);
		Report.bDetectedSkinningSpike = bDetectedNonFiniteVertex || !FMath::IsFinite(Report.PeakVertexJumpMm) || (Report.PeakVertexJumpMm > MaxAllowedJumpMm) || bDetectedEdgeTearExplosion;
		Report.bDetectedFootSkate = !FMath::IsFinite(Report.PeakFootSlideCmPerSec) || (Report.PeakFootSlideCmPerSec > MaxAllowedFootSlideCmPerSec);
		Report.bPassed = (!Report.bDetectedFrozenMotion && !Report.bDetectedSkinningSpike && !Report.bDetectedFootSkate);

		if (Report.bDetectedSkinningSpike) Report.FailureCode = TEXT("SKINNING_OR_VAT_SPIKE_EXPLOSION");
		else if (Report.bDetectedFrozenMotion) Report.FailureCode = TEXT("FROZEN_LOCOMOTION_OR_VAT");
		else if (Report.bDetectedFootSkate) Report.FailureCode = TEXT("FOOT_SKATE_SLIP");

		if (!OptionalDiagnosticStripPngPath.IsEmpty() && Report.PhaseSamples.Num() > 0)
		{
			const int32 W = 768;
			const int32 H = 220;
			TArray<FColor> Canvas;
			Canvas.Init(FColor(18, 20, 24, 255), W * H);
			DrawBitmapText(
				Canvas, W, H,
				FString::Printf(TEXT("LOCOMOTION/VAT: %s"),
					Report.bPassed ? TEXT("PASS") : *Report.FailureCode),
				12, 8, Report.bPassed ? FColor(60, 220, 110, 255) : FColor(245, 70, 70, 255), 2);
			DrawBitmapText(
				Canvas, W, H,
				FString::Printf(TEXT("DISP=%.2fCM | JUMP=%.1fMM | SLIDE=%.1fCM/S%s"),
					Report.PeakMeanDisplacementCm, Report.PeakVertexJumpMm, Report.PeakFootSlideCmPerSec,
					bApplyInPlaceTreadmillBelt ? TEXT(" (TREADMILL RESIDUAL)") : TEXT("")),
				12, 30, FColor(205, 215, 230, 255), 1);

			// Plot phase jump bars
			const int32 PlotX0 = 24, PlotY0 = 48, PlotW = W - 48, PlotH = 148;
			DrawRectOutline(Canvas, W, H, PlotX0, PlotY0, PlotX0 + PlotW, PlotY0 + PlotH, FColor(70, 75, 85, 255), 1);
			const float MaxScale = FMath::Max(MaxAllowedJumpMm * 1.25f, Report.PeakVertexJumpMm * 1.1f);
			const int32 N = Report.PhaseSamples.Num();
			for (int32 i = 0; i < N; ++i)
			{
				const int32 Bx0 = PlotX0 + 6 + (i * (PlotW - 12)) / FMath::Max(1, N);
				const int32 Bx1 = PlotX0 + 6 + ((i + 1) * (PlotW - 12)) / FMath::Max(1, N) - 6;
				const float Norm = FMath::Clamp(Report.PhaseSamples[i].MaxVertexJumpMm / FMath::Max(MaxScale, 1.0f), 0.0f, 1.0f);
				const int32 By0 = PlotY0 + PlotH - FMath::RoundToInt(Norm * (PlotH - 8));
				const FColor BarCol = (Report.PhaseSamples[i].MaxVertexJumpMm > MaxAllowedJumpMm)
					? FColor(245, 70, 70, 255) : FColor(75, 195, 245, 255);
				for (int32 y = By0; y < PlotY0 + PlotH - 2; ++y)
				{
					for (int32 x = Bx0; x <= FMath::Max(Bx0, Bx1); ++x)
					{
						Canvas[y * W + x] = BarCol;
					}
				}
			}
			if (SaveColorBufferToPng(OptionalDiagnosticStripPngPath, W, H, Canvas))
			{
				Report.DiagnosticStripPngPath = FPaths::ConvertRelativePathToFull(OptionalDiagnosticStripPngPath);
			}
		}

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — LocomotionVat] %s (%s, %d phases) | PeakDisp=%.2fcm PeakJump=%.1fmm PeakFootSlide=%.1fcm/s"),
			*Report.ComponentName, Report.bPassed ? TEXT("PASS") : *Report.FailureCode,
			Report.EvaluatedPhaseCount, Report.PeakMeanDisplacementCm, Report.PeakVertexJumpMm, Report.PeakFootSlideCmPerSec);
		return Report;
	}
}

#endif // ADO_WITH_LOCOMOTION_VAT

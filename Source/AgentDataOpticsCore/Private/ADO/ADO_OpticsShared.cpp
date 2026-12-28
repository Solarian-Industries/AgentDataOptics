// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Shared UE 5.9 pure-C++ Data Optics primitives implementation (ZERO UHT macros).

#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_RhiGuards.h"

#include "Animation/AnimInstance.h"
#include "AnimationRuntime.h"
#include "ClothCollisionSource.h"
#include "Components/ActorComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SceneComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkinnedAsset.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Materials/MaterialInterface.h"
#include "UObject/Package.h"
#include "UObject/UnrealType.h"

namespace ADO_NS
{
	namespace OpticsSharedInternal
	{
		struct FSkinnedMeshSpaceBaseAccessor : public USkinnedMeshComponent
		{
			static bool WriteAndFlip(USkinnedMeshComponent* Comp, const TArray<FTransform>& NewTransforms)
			{
				if (!IsValid(Comp) || NewTransforms.Num() == 0) return false;
				TArray<FTransform>& Editable = Comp->GetEditableComponentSpaceTransforms();
				if (Editable.Num() != NewTransforms.Num()) return false;
				Editable = NewTransforms;
				FSkinnedMeshSpaceBaseAccessor* Acc = static_cast<FSkinnedMeshSpaceBaseAccessor*>(Comp);
				// Mirror UE 5.9 USkeletalMeshComponent::ApplyEditedComponentSpaceTransforms (SkeletalMeshComponent.cpp:1240-1248):
				// flip double-buffered SpaceBases directly without broadcasting OnBoneTransformsFinalizedMC, and refresh bounds.
				Acc->bNeedToFlipSpaceBaseBuffers = true;
				Acc->bHasValidBoneTransform = false;
				Acc->FlipEditableSpaceBases();
				Acc->bHasValidBoneTransform = true;
				Comp->InvalidateCachedBounds();
				Comp->UpdateBounds();
				return true;
			}
		};

		static bool FindFootAndToeWorldLocations(
			const USkinnedMeshComponent* SkinnedComp,
			bool bAllowRefPoseFallback,
			FVector& OutFootWorld,
			FVector& OutToeWorld)
		{
			if (!IsValid(SkinnedComp)) return false;
			const USkinnedAsset* Asset = SkinnedComp->GetSkinnedAsset();
			if (!Asset) return false;

			static const TPair<const TCHAR*, const TCHAR*> KnownPairs[] = {
				{ TEXT("foot_l"), TEXT("ball_l") },
				{ TEXT("foot_r"), TEXT("ball_r") },
				{ TEXT("LeftFoot"), TEXT("LeftToeBase") },
				{ TEXT("RightFoot"), TEXT("RightToeBase") },
				{ TEXT("mixamorig:LeftFoot"), TEXT("mixamorig:LeftToeBase") },
				{ TEXT("mixamorig:RightFoot"), TEXT("mixamorig:RightToeBase") },
				{ TEXT("CC_Base_L_Foot"), TEXT("CC_Base_L_ToeBase") },
				{ TEXT("CC_Base_R_Foot"), TEXT("CC_Base_R_ToeBase") },
				{ TEXT("Bip01_L_Foot"), TEXT("Bip01_L_Toe0") },
				{ TEXT("Bip01_R_Foot"), TEXT("Bip01_R_Toe0") },
				{ TEXT("foot.L"), TEXT("toe.L") },
				{ TEXT("foot.R"), TEXT("toe.R") },
				{ TEXT("DEF-foot.L"), TEXT("DEF-toe.L") },
				{ TEXT("DEF-foot.R"), TEXT("DEF-toe.R") },
			};

			for (const TPair<const TCHAR*, const TCHAR*>& Pair : KnownPairs)
			{
				FVector FootLoc = FVector::ZeroVector;
				FVector ToeLoc = FVector::ZeroVector;
				if (TryGetValidBoneWorldLocation(SkinnedComp, FName(Pair.Key), FootLoc, bAllowRefPoseFallback) &&
					TryGetValidBoneWorldLocation(SkinnedComp, FName(Pair.Value), ToeLoc, bAllowRefPoseFallback) &&
					FVector::DistSquared(FootLoc, ToeLoc) > 1.0)
				{
					OutFootWorld = FootLoc;
					OutToeWorld = ToeLoc;
					return true;
				}
			}

			// Fallback: scan RefSkeleton for matching left/right foot + ball/toe pair
			const FReferenceSkeleton& RefSkel = Asset->GetRefSkeleton();
			int32 FootL = INDEX_NONE, BallL = INDEX_NONE, FootR = INDEX_NONE, BallR = INDEX_NONE;
			for (int32 b = 0; b < RefSkel.GetRawBoneNum(); ++b)
			{
				const FString Low = RefSkel.GetBoneName(b).ToString().ToLower();
				if (Low.Contains(TEXT("ik")) || Low.Contains(TEXT("vb")) || Low.Contains(TEXT("target"))) continue;
				const bool bIsL = Low.Contains(TEXT("left")) || Low.EndsWith(TEXT("_l")) || Low.EndsWith(TEXT(".l")) || Low.Contains(TEXT("_l_"));
				const bool bIsR = Low.Contains(TEXT("right")) || Low.EndsWith(TEXT("_r")) || Low.EndsWith(TEXT(".r")) || Low.Contains(TEXT("_r_"));
				if (FootL == INDEX_NONE && bIsL && !bIsR && Low.Contains(TEXT("foot"))) FootL = b;
				else if (FootR == INDEX_NONE && bIsR && !bIsL && Low.Contains(TEXT("foot"))) FootR = b;
				else if (BallL == INDEX_NONE && bIsL && !bIsR && (Low.Contains(TEXT("ball")) || Low.Contains(TEXT("toe")))) BallL = b;
				else if (BallR == INDEX_NONE && bIsR && !bIsL && (Low.Contains(TEXT("ball")) || Low.Contains(TEXT("toe")))) BallR = b;
			}
			auto TryPairIdx = [&](int32 FIdx, int32 TIdx) -> bool
			{
				if (FIdx == INDEX_NONE || TIdx == INDEX_NONE) return false;
				FTransform FXf, TXf;
				if (TryGetValidBoneWorldTransform(SkinnedComp, FIdx, FXf, bAllowRefPoseFallback) &&
					TryGetValidBoneWorldTransform(SkinnedComp, TIdx, TXf, bAllowRefPoseFallback) &&
					FVector::DistSquared(FXf.GetLocation(), TXf.GetLocation()) > 1.0)
				{
					OutFootWorld = FXf.GetLocation();
					OutToeWorld = TXf.GetLocation();
					return true;
				}
				return false;
			};
			return TryPairIdx(FootL, BallL) || TryPairIdx(FootR, BallR);
		}
	} // namespace OpticsSharedInternal

	bool GetSkelUpdateAnimationInEditor(const USkeletalMeshComponent* Comp)
	{
#if WITH_EDITOR
		return IsValid(Comp) ? Comp->GetUpdateAnimationInEditor() : false;
#else
		(void)Comp;
		return false;
#endif
	}

	void SetSkelUpdateAnimationInEditor(USkeletalMeshComponent* Comp, bool bValue)
	{
		if (IsValid(Comp))
		{
			Comp->SetUpdateAnimationInEditor(bValue);
		}
	}

	bool GetSkelUpdateClothInEditor(const USkeletalMeshComponent* Comp)
	{
#if WITH_EDITOR
		return IsValid(Comp) ? Comp->GetUpdateClothInEditor() : false;
#else
		(void)Comp;
		return false;
#endif
	}

	void SetSkelUpdateClothInEditor(USkeletalMeshComponent* Comp, bool bValue)
	{
		if (IsValid(Comp))
		{
			Comp->SetUpdateClothInEditor(bValue);
		}
	}

	void FinalizeBoneTransformsAndRefreshFollowers(USkinnedMeshComponent* Comp, bool bMarkRenderDirty)
	{
		if (!IsValid(Comp)) return;
		TWeakObjectPtr<USkinnedMeshComponent> WeakComp(Comp);
		Comp->UpdateComponentToWorld();
		if (!WeakComp.IsValid()) return;
		Comp->FinalizeBoneTransform();
		// UE 5.9 USkeletalMeshComponent::FinalizeBoneTransform dispatches OnBoneTransformsFinalizedMC which may destroy Comp.
		if (!WeakComp.IsValid()) return;
		Comp->RefreshFollowerComponents();
		if (bMarkRenderDirty && WeakComp.IsValid())
		{
			Comp->MarkRenderTransformDirty();
			Comp->MarkRenderDynamicDataDirty();
		}
	}

	bool WriteComponentSpaceTransformsAndRefreshFollowers(
		USkinnedMeshComponent* Comp,
		const TArray<FTransform>& NewTransforms)
	{
		if (!OpticsSharedInternal::FSkinnedMeshSpaceBaseAccessor::WriteAndFlip(Comp, NewTransforms))
		{
			return false;
		}
		if (!IsValid(Comp)) return false;
		Comp->UpdateComponentToWorld();
		Comp->RefreshFollowerComponents();
		Comp->MarkRenderTransformDirty();
		Comp->MarkRenderDynamicDataDirty();
		return true;
	}

	void RefreshComponentMorphCurvesWithoutAnimEval(
		USkeletalMeshComponent* Comp,
		bool bAlsoRefreshLeaderFollowers,
		bool bFlushEndOfFrame)
	{
		if (!IsValid(Comp)) return;
		TWeakObjectPtr<USkeletalMeshComponent> WeakComp(Comp);

		// Join any in-flight parallel cloth simulation and animation evaluation tasks safely before touching transforms or curves
		Comp->WaitForExistingParallelClothSimulation_GameThread();
		if (!WeakComp.IsValid()) return;
		(void)Comp->GetBoneSpaceTransformsView();
		if (!WeakComp.IsValid()) return;

		if (Comp->GetNumComponentSpaceTransforms() == 0 && !Comp->LeaderPoseComponent.IsValid())
		{
			if (Comp->AllocateTransformData())
			{
				const bool bPrevEnableAnim = (Comp->bEnableAnimation != 0);
				const bool bPrevSuppress = (Comp->bSuppressNotifyEventDispatch != 0);
				Comp->bSuppressNotifyEventDispatch = true;
				if (!bPrevEnableAnim)
				{
					Comp->bEnableAnimation = true;
				}
				Comp->RefreshBoneTransforms(nullptr);
				if (!WeakComp.IsValid()) return;
				Comp->bEnableAnimation = bPrevEnableAnim;
				Comp->bSuppressNotifyEventDispatch = bPrevSuppress;
			}
		}

		const USkeletalMesh* Mesh = Comp->GetSkeletalMeshAsset();
		if (!IsValid(Mesh)) return;

		// Merge active AnimInstance / LinkedAnimInstances / PostProcessInstance morph curves FIRST (honoring
		// GetAllowedAnimCurveEvaluate() and !GetDisablePostProcessBlueprint()), then overlay LeaderPoseComponent
		// and explicit Comp->GetMorphTargetCurves() STRICTLY LAST so SetMorphTarget weights (including 0.0f)
		// always win over clip/AnimBP curves without calling RefreshCurves() or advancing animation time.
		TMap<FName, float> CombinedMorphCurves;
		auto AccumulateInstMorphCurves = [&CombinedMorphCurves](const UAnimInstance* Inst)
		{
			if (IsValid(Inst))
			{
				Inst->AppendAnimationCurveList(EAnimCurveType::MorphTargetCurve, CombinedMorphCurves);
			}
		};

		USkeletalMeshComponent* LeaderSMC = Cast<USkeletalMeshComponent>(Comp->LeaderPoseComponent.Get());
		if (IsValid(LeaderSMC))
		{
			TWeakObjectPtr<USkeletalMeshComponent> WeakLeader(LeaderSMC);
			LeaderSMC->WaitForExistingParallelClothSimulation_GameThread();
			if (!WeakComp.IsValid() || !WeakLeader.IsValid()) return;
			(void)LeaderSMC->GetBoneSpaceTransformsView();
			if (!WeakComp.IsValid() || !WeakLeader.IsValid()) return;
			if (LeaderSMC->GetAllowedAnimCurveEvaluate())
			{
				AccumulateInstMorphCurves(LeaderSMC->GetAnimInstance());
				PRAGMA_DISABLE_DEPRECATION_WARNINGS
				for (const UAnimInstance* LinkedInst : AsConst(*LeaderSMC).GetLinkedAnimInstances())
				{
					AccumulateInstMorphCurves(LinkedInst);
				}
				PRAGMA_ENABLE_DEPRECATION_WARNINGS
				if (!LeaderSMC->GetDisablePostProcessBlueprint())
				{
					AccumulateInstMorphCurves(LeaderSMC->GetPostProcessInstance());
				}
			}
		}
		if (Comp->GetAllowedAnimCurveEvaluate())
		{
			if (!IsValid(LeaderSMC))
			{
				AccumulateInstMorphCurves(Comp->GetAnimInstance());
				PRAGMA_DISABLE_DEPRECATION_WARNINGS
				for (const UAnimInstance* LinkedInst : AsConst(*Comp).GetLinkedAnimInstances())
				{
					AccumulateInstMorphCurves(LinkedInst);
				}
				PRAGMA_ENABLE_DEPRECATION_WARNINGS
			}
			if (!Comp->GetDisablePostProcessBlueprint())
			{
				AccumulateInstMorphCurves(Comp->GetPostProcessInstance());
			}
		}
		if (IsValid(LeaderSMC))
		{
			for (const TPair<FName, float>& KV : LeaderSMC->GetMorphTargetCurves())
			{
				CombinedMorphCurves.Add(KV.Key, KV.Value);
			}
		}
		for (const TPair<FName, float>& KV : Comp->GetMorphTargetCurves())
		{
			CombinedMorphCurves.Add(KV.Key, KV.Value);
		}

		Comp->ActiveMorphTargets.Reset();
		Comp->MorphTargetWeights.SetNumZeroed(Mesh->GetMorphTargets().Num());
		if (CombinedMorphCurves.Num() > 0)
		{
			FAnimationRuntime::AppendActiveMorphTargets(Mesh, CombinedMorphCurves, Comp->ActiveMorphTargets, Comp->MorphTargetWeights);
		}

		// Bump bone transform revision + force MeshObject update via public ClearMotionVector(), refresh kinematic/per-poly
		// physics bodies, flip editable space bases before refreshing followers, and update cloth transform.
		Comp->FinalizeBoneTransform();
		if (!WeakComp.IsValid()) return;
		Comp->UpdateComponentToWorld();
		Comp->RefreshFollowerComponents();
		Comp->ClearMotionVector();
		if (Comp->GetNumComponentSpaceTransforms() > 0 && (Comp->Bodies.Num() > 0 || Comp->bEnablePerPolyCollision))
		{
			Comp->UpdateKinematicBonesToAnim(Comp->GetComponentSpaceTransforms(), ETeleportType::TeleportPhysics, /*bNeedsSkinning=*/true);
		}
		if (!WeakComp.IsValid()) return;
		Comp->MarkRenderTransformDirty();
		Comp->MarkRenderDynamicDataDirty();
		Comp->UpdateClothTransform();

		if (bAlsoRefreshLeaderFollowers && WeakComp.IsValid())
		{
			// Snapshot UE 5.9 GetFollowerPoseComponents() so ownerless FPreviewScene followers AND cross-actor followers are refreshed.
			TArray<TWeakObjectPtr<USkinnedMeshComponent>> FollowerSnapshot = Comp->GetFollowerPoseComponents();
			for (const TWeakObjectPtr<USkinnedMeshComponent>& WeakFol : FollowerSnapshot)
			{
				USkeletalMeshComponent* Follower = Cast<USkeletalMeshComponent>(WeakFol.Get());
				if (IsValid(Follower) && Follower != Comp && Follower->LeaderPoseComponent.Get() == Comp)
				{
					RefreshComponentMorphCurvesWithoutAnimEval(Follower, /*bAlsoRefreshLeaderFollowers=*/false, /*bFlushEndOfFrame=*/false);
				}
			}
		}

		if (bFlushEndOfFrame && WeakComp.IsValid())
		{
			if (UWorld* W = Comp->GetWorld(); IsValid(W))
			{
				W->SendAllEndOfFrameUpdates();
			}
		}
	}

	bool StepSkeletalClothSimulationSync(USkeletalMeshComponent* Comp, int32 Substeps, float SubDt)
	{
		if (!IsValid(Comp) || Substeps <= 0 || SubDt <= 0.0f) return false;
		if (Comp->bDisableClothSimulation || Comp->GetClothingSimulationInteractor() == nullptr) return false;

		TWeakObjectPtr<USkeletalMeshComponent> WeakComp(Comp);
		FScopedIntCVarOverrides ScopedClothSync(/*bInFlushBeforeAndAfter=*/false);
		ScopedClothSync.OverrideInt(TEXT("p.ChaosCloth.UseTimeStepSmoothing"), 0);
		ScopedClothSync.OverrideInt(TEXT("p.ClothPhysics.WaitForParallelClothTask"), 0);

		const bool bPrevWaitParallel = Comp->bWaitForParallelClothTask;
		const EVisibilityBasedAnimTickOption PrevVisTick = Comp->VisibilityBasedAnimTickOption;
		Comp->bWaitForParallelClothTask = false;
		// UE 5.9 SkeletalMeshComponentPhysics.cpp:3833-3849 skips TickClothing on offscreen components unless
		// VisibilityBasedAnimTickOption is AlwaysTickPose or AlwaysTickPoseAndRefreshBones.
		Comp->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
		bool bCompleted = true;
		for (int32 i = 0; i < Substeps; ++i)
		{
			USkeletalMeshComponent* Live = WeakComp.Get();
			if (!IsValid(Live) || Live->bDisableClothSimulation || Live->GetClothingSimulationInteractor() == nullptr)
			{
				bCompleted = false;
				break;
			}
			Live->TickClothing(SubDt, Live->ClothTickFunction);
			if (!WeakComp.IsValid())
			{
				bCompleted = false;
				break;
			}
			Live->WaitForExistingParallelClothSimulation_GameThread();
		}
		if (USkeletalMeshComponent* Live = WeakComp.Get(); IsValid(Live))
		{
			Live->bWaitForParallelClothTask = bPrevWaitParallel;
			Live->VisibilityBasedAnimTickOption = PrevVisTick;
			Live->MarkRenderDynamicDataDirty();
		}
		return bCompleted && WeakComp.IsValid();
	}

	FScopedSkeletalAuditGuard::FScopedSkeletalAuditGuard(
		USkeletalMeshComponent* InComp,
		const FSkeletalAuditGuardOptions& InOptions)
	{
		Attach(InComp, InOptions);
	}

	FScopedSkeletalAuditGuard::~FScopedSkeletalAuditGuard()
	{
		Restore();
	}

	FScopedSkeletalAuditGuard::FScopedSkeletalAuditGuard(FScopedSkeletalAuditGuard&& Other) noexcept
		: WeakComp(Other.WeakComp)
		, Options(Other.Options)
		, bAttached(Other.bAttached)
		, bPrevEnableAnim(Other.bPrevEnableAnim)
		, bPrevSuppressNotifies(Other.bPrevSuppressNotifies)
		, bPrevEnableURO(Other.bPrevEnableURO)
		, bPrevPauseAnims(Other.bPrevPauseAnims)
		, PrevVisTick(Other.PrevVisTick)
		, bPrevWaitParallelCloth(Other.bPrevWaitParallelCloth)
		, bPrevAnimInEditor(Other.bPrevAnimInEditor)
		, bPrevClothInEditor(Other.bPrevClothInEditor)
		, bCreatedTempCloth(Other.bCreatedTempCloth)
	{
		Other.bAttached = false;
		Other.WeakComp.Reset();
	}

	FScopedSkeletalAuditGuard& FScopedSkeletalAuditGuard::operator=(FScopedSkeletalAuditGuard&& Other) noexcept
	{
		if (this != &Other)
		{
			Restore();
			WeakComp = Other.WeakComp;
			Options = Other.Options;
			bAttached = Other.bAttached;
			bPrevEnableAnim = Other.bPrevEnableAnim;
			bPrevSuppressNotifies = Other.bPrevSuppressNotifies;
			bPrevEnableURO = Other.bPrevEnableURO;
			bPrevPauseAnims = Other.bPrevPauseAnims;
			PrevVisTick = Other.PrevVisTick;
			bPrevWaitParallelCloth = Other.bPrevWaitParallelCloth;
			bPrevAnimInEditor = Other.bPrevAnimInEditor;
			bPrevClothInEditor = Other.bPrevClothInEditor;
			bCreatedTempCloth = Other.bCreatedTempCloth;
			Other.bAttached = false;
			Other.WeakComp.Reset();
		}
		return *this;
	}

	void FScopedSkeletalAuditGuard::Attach(
		USkeletalMeshComponent* InComp,
		const FSkeletalAuditGuardOptions& InOptions)
	{
		Restore();
		if (!IsValid(InComp)) return;

		WeakComp = InComp;
		Options = InOptions;
		bAttached = true;
		bPrevEnableAnim = (InComp->bEnableAnimation != 0);
		bPrevSuppressNotifies = (InComp->bSuppressNotifyEventDispatch != 0);
		bPrevEnableURO = (InComp->bEnableUpdateRateOptimizations != 0);
		bPrevPauseAnims = (InComp->bPauseAnims != 0);
		PrevVisTick = InComp->VisibilityBasedAnimTickOption;
		bPrevWaitParallelCloth = InComp->bWaitForParallelClothTask;
		bPrevAnimInEditor = GetSkelUpdateAnimationInEditor(InComp);
		bPrevClothInEditor = GetSkelUpdateClothInEditor(InComp);
		bCreatedTempCloth = false;

		if (Options.bSuppressNotifies)
		{
			InComp->bSuppressNotifyEventDispatch = true;
		}
		if (Options.bDisableURO)
		{
			InComp->bEnableUpdateRateOptimizations = false;
		}
		if (Options.bUnpauseAnims)
		{
			InComp->bPauseAnims = false;
		}
		if (Options.bForceAlwaysTickPose)
		{
			InComp->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
		}
		if (Options.bForceEnableAnimation)
		{
			InComp->bEnableAnimation = true;
		}
		if (Options.bEnableEditorAnimation)
		{
			SetSkelUpdateAnimationInEditor(InComp, true);
		}
		if (Options.bEnableEditorCloth)
		{
			InComp->bWaitForParallelClothTask = false;
			SetSkelUpdateClothInEditor(InComp, true);
			if (Options.bCreateTempClothActorsIfNeeded &&
				!InComp->bDisableClothSimulation &&
				InComp->GetClothingSimulationInteractor() == nullptr)
			{
				const USkeletalMesh* SM = InComp->GetSkeletalMeshAsset();
				if (SM && !SM->IsCompiling() && SM->GetMeshClothingAssets().Num() > 0)
				{
					InComp->RecreateClothingActors();
					bCreatedTempCloth = (InComp->GetClothingSimulationInteractor() != nullptr);
				}
			}
		}
	}

	void FScopedSkeletalAuditGuard::Restore()
	{
		if (!bAttached) return;
		bAttached = false;

		USkeletalMeshComponent* Comp = WeakComp.Get();
		WeakComp.Reset();
		if (!IsValid(Comp)) return;

		Comp->WaitForExistingParallelClothSimulation_GameThread();
		if (!IsValid(Comp)) return;

		// Restore internal flags BEFORE RecreateClothingActors() so UE 5.9 releases transient Editor cloth actors cleanly.
		if (Options.bSuppressNotifies)
		{
			Comp->bSuppressNotifyEventDispatch = bPrevSuppressNotifies;
		}
		if (Options.bDisableURO)
		{
			Comp->bEnableUpdateRateOptimizations = bPrevEnableURO;
		}
		if (Options.bUnpauseAnims)
		{
			Comp->bPauseAnims = bPrevPauseAnims;
		}
		if (Options.bForceAlwaysTickPose)
		{
			Comp->VisibilityBasedAnimTickOption = PrevVisTick;
		}
		if (Options.bForceEnableAnimation)
		{
			Comp->bEnableAnimation = bPrevEnableAnim;
		}
		if (Options.bEnableEditorAnimation)
		{
			SetSkelUpdateAnimationInEditor(Comp, bPrevAnimInEditor);
		}
		if (Options.bEnableEditorCloth)
		{
			SetSkelUpdateClothInEditor(Comp, bPrevClothInEditor);
			Comp->bWaitForParallelClothTask = bPrevWaitParallelCloth;
			if (bCreatedTempCloth || Options.bRecreateClothOnRestore)
			{
				Comp->RecreateClothingActors();
				Comp->UpdateClothTransform();
				Comp->MarkRenderDynamicDataDirty();
			}
		}
		bCreatedTempCloth = false;
	}

	// -------------------------------------------------------------------------
	// 2. Translucent / Sheer / Glass Depth-Proxy AOV Helpers
	// -------------------------------------------------------------------------

	bool IsComponentPurelyTranslucentMaterial(const UPrimitiveComponent* Prim)
	{
		if (!IsValid(Prim)) return false;
		const int32 NumMats = Prim->GetNumMaterials();
		if (NumMats <= 0) return false;
		for (int32 i = 0; i < NumMats; ++i)
		{
			const UMaterialInterface* Mat = Prim->GetMaterial(i);
			// A null slot renders opaque WorldGridMaterial on GPU — do not classify as purely translucent.
			if (!Mat || !IsTranslucentBlendMode(Mat->GetBlendMode()))
			{
				return false;
			}
		}
		return true;
	}

	bool DoesComponentUseAnyTranslucentMaterial(const UPrimitiveComponent* Prim)
	{
		if (!IsValid(Prim)) return false;
		const int32 NumMats = Prim->GetNumMaterials();
		for (int32 i = 0; i < NumMats; ++i)
		{
			if (const UMaterialInterface* Mat = Prim->GetMaterial(i); Mat && IsTranslucentBlendMode(Mat->GetBlendMode()))
			{
				return true;
			}
		}
		return false;
	}

	bool MergeSoftwareTranslucentIntoAovFrame(
		FAovFrame& InOutComposite,
		const TArray<const FActualGpuMeshReadbackData*>& TranslucentGeoms,
		const FVector& CamLoc,
		const FRotator& CamRot,
		bool bOrthographic,
		float OrthoWidthOrFov,
		int32 Res,
		float MaxValidDepth,
		bool bPreserveExistingHdr,
		TBitArray<>* OutFilledTranslucentMask)
	{
		if (TranslucentGeoms.Num() == 0 || Res <= 0) return false;
		const int32 TotalPx = Res * Res;
		if (InOutComposite.DepthPixels.Num() != TotalPx) return false;

		FAovFrame SwOverlay;
		FCaptureSession::SoftwareRasterizeAovFrame(
			TranslucentGeoms,
			CamLoc,
			CamRot,
			bOrthographic,
			OrthoWidthOrFov,
			Res,
			SwOverlay);
		if (SwOverlay.DepthPixels.Num() != TotalPx || SwOverlay.NormalPixels.Num() != TotalPx) return false;

		if (OutFilledTranslucentMask)
		{
			OutFilledTranslucentMask->Init(false, TotalPx);
		}
		const bool bHasBase = (InOutComposite.BaseColorPixels.Num() == TotalPx);
		const bool bHasNorm = (InOutComposite.NormalPixels.Num() == TotalPx);
		const bool bHasHdr = (InOutComposite.HdrColorPixels.Num() == TotalPx);
		bool bFilledAny = false;

		for (int32 i = 0; i < TotalPx; ++i)
		{
			const float SwD = SwOverlay.DepthPixels[i].R;
			if (!FMath::IsFinite(SwD) || SwD <= 0.5f || SwD >= MaxValidDepth) continue;
			const float GpuD = InOutComposite.DepthPixels[i].R;
			const bool bGpuIsBackground = (!FMath::IsFinite(GpuD) || GpuD <= 0.5f || GpuD >= MaxValidDepth);
			if (bGpuIsBackground || SwD < GpuD)
			{
				InOutComposite.DepthPixels[i].R = SwD;
				if (bHasNorm)
				{
					InOutComposite.NormalPixels[i] = SwOverlay.NormalPixels[i];
				}
				if (bHasBase && bGpuIsBackground)
				{
					InOutComposite.BaseColorPixels[i] = FLinearColor(0.55f, 0.58f, 0.64f, 1.0f);
				}
				if (bHasHdr && !bPreserveExistingHdr && bGpuIsBackground && SwOverlay.HdrColorPixels.IsValidIndex(i))
				{
					InOutComposite.HdrColorPixels[i] = SwOverlay.HdrColorPixels[i];
				}
				if (OutFilledTranslucentMask)
				{
					(*OutFilledTranslucentMask)[i] = true;
				}
				bFilledAny = true;
			}
		}
		return bFilledAny;
	}

	// -------------------------------------------------------------------------
	// 3. Intrinsic Skeleton & Actor Coordinate Frames
	// -------------------------------------------------------------------------

	FIntrinsicCharacterFrame DeriveIntrinsicCharacterFrame(
		const USkinnedMeshComponent* SkinnedComp,
		bool bAllowRefPoseFallback)
	{
		FIntrinsicCharacterFrame Frame;
		if (!IsValid(SkinnedComp)) return Frame;

		const FTransform CompXf = SkinnedComp->GetComponentTransform();
		Frame.Origin = CompXf.GetLocation();
		Frame.UpAxis = CompXf.GetUnitAxis(EAxis::Z).GetSafeNormal();
		Frame.LeftAxis = CompXf.GetUnitAxis(EAxis::X).GetSafeNormal();
		Frame.FwdAxis = CompXf.GetUnitAxis(EAxis::Y).GetSafeNormal();
		if (Frame.UpAxis.IsNearlyZero()) Frame.UpAxis = FVector::UpVector;
		if (Frame.LeftAxis.IsNearlyZero()) Frame.LeftAxis = FVector::ForwardVector;
		if (Frame.FwdAxis.IsNearlyZero()) Frame.FwdAxis = FVector::RightVector;

		FHumanoidSkeletonLandmarks LM;
		ResolveHumanoidSkeletonLandmarks(SkinnedComp, LM, bAllowRefPoseFallback);
		if (LM.bHasPelvis)
		{
			Frame.Origin = LM.PelvisLoc;
		}
		if (LM.bHasPelvis && (LM.bHasNeck || LM.bHasSpineTop))
		{
			const FVector TopPt = LM.bHasNeck ? LM.NeckLoc : LM.SpineTopLoc;
			const FVector CandUp = (TopPt - LM.PelvisLoc).GetSafeNormal();
			if (!CandUp.IsNearlyZero())
			{
				Frame.UpAxis = CandUp;
				Frame.bDerivedFromSkeleton = true;
			}
		}

		// True 3D lateral orthogonalization against UpAxis (never flattens Lat.Z = 0 so prone/bowing poses work!)
		if (LM.bHasClavicles || LM.bHasUpperArms)
		{
			const FVector RawLeft = LM.bHasClavicles ? (LM.ClavicleLLoc - LM.ClavicleRLoc) : (LM.UpperArmLLoc - LM.UpperArmRLoc);
			const FVector OrthoLeft = (RawLeft - Frame.UpAxis * FVector::DotProduct(RawLeft, Frame.UpAxis)).GetSafeNormal();
			if (!OrthoLeft.IsNearlyZero())
			{
				Frame.LeftAxis = OrthoLeft;
				const FVector CandFwd = FVector::CrossProduct(Frame.UpAxis, Frame.LeftAxis).GetSafeNormal();
				if (!CandFwd.IsNearlyZero())
				{
					Frame.FwdAxis = CandFwd;
					Frame.bDerivedFromSkeleton = true;
				}
			}
		}

		// Verify forward polarity via anatomical front landmarks (Eyes relative to Head/Neck, then Toe/Ball relative to Foot)
		// so mirrored, negative-scaled, or reversed-axis rigs never swap Front and Back!
		FVector PolarityHint = FVector::ZeroVector;
		if (LM.bHasEyes && (LM.bHasHead || LM.bHasNeck))
		{
			const FVector EyeMid = 0.5 * (LM.EyeLLoc + LM.EyeRLoc);
			const FVector RefPt = LM.bHasHead ? LM.HeadWorldTransform.GetLocation() : LM.NeckLoc;
			FVector EyeFwd = EyeMid - RefPt;
			EyeFwd -= Frame.UpAxis * FVector::DotProduct(EyeFwd, Frame.UpAxis);
			if (EyeFwd.SizeSquared() > 0.25)
			{
				PolarityHint = EyeFwd.GetSafeNormal();
			}
		}
		if (PolarityHint.IsNearlyZero())
		{
			FVector FootWorld = FVector::ZeroVector;
			FVector ToeWorld = FVector::ZeroVector;
			if (OpticsSharedInternal::FindFootAndToeWorldLocations(SkinnedComp, bAllowRefPoseFallback, FootWorld, ToeWorld))
			{
				FVector ToeFwd = ToeWorld - FootWorld;
				ToeFwd -= Frame.UpAxis * FVector::DotProduct(ToeFwd, Frame.UpAxis);
				if (ToeFwd.SizeSquared() > 1.0)
				{
					PolarityHint = ToeFwd.GetSafeNormal();
				}
			}
		}
		if (!PolarityHint.IsNearlyZero())
		{
			Frame.bPolarityVerified = true;
			if (FVector::DotProduct(PolarityHint, Frame.FwdAxis) < -0.20)
			{
				Frame.FwdAxis = -Frame.FwdAxis;
				Frame.LeftAxis = -Frame.LeftAxis;
			}
		}

		// Guarantee strict UE orthonormal frame: Cross(UpAxis, LeftAxis) == FwdAxis even when UpAxis tilted without clavicles
		Frame.LeftAxis = FVector::CrossProduct(Frame.FwdAxis, Frame.UpAxis).GetSafeNormal();
		if (Frame.LeftAxis.IsNearlyZero())
		{
			const FVector Ref = (FMath::Abs(Frame.UpAxis.Z) < 0.9) ? FVector::UpVector : FVector::ForwardVector;
			Frame.LeftAxis = FVector::CrossProduct(Ref, Frame.UpAxis).GetSafeNormal();
		}
		Frame.FwdAxis = FVector::CrossProduct(Frame.UpAxis, Frame.LeftAxis).GetSafeNormal();
		return Frame;
	}

	FIntrinsicCharacterFrame DeriveActorLookdevFrame(const AActor* TargetActor)
	{
		FIntrinsicCharacterFrame Frame;
		if (!IsValid(TargetActor)) return Frame;

		TArray<UPrimitiveComponent*> Prims;
		CollectActorHierarchyPrimitiveComponents(const_cast<AActor*>(TargetActor), Prims, /*bIncludeAttachedChildActors=*/true);
		const USkinnedMeshComponent* BestHumanoid = nullptr;
		for (const UPrimitiveComponent* P : Prims)
		{
			const USkinnedMeshComponent* Sk = Cast<USkinnedMeshComponent>(P);
			if (!IsValid(Sk) || !Sk->IsVisible() || !Sk->GetSkinnedAsset()) continue;
			const FIntrinsicCharacterFrame Cand = DeriveIntrinsicCharacterFrame(Sk, /*bAllowRefPoseFallback=*/true);
			if (Cand.bDerivedFromSkeleton)
			{
				if (!BestHumanoid || Cand.bPolarityVerified)
				{
					Frame = Cand;
					BestHumanoid = Sk;
					if (Cand.bPolarityVerified) break;
				}
			}
		}
		if (BestHumanoid != nullptr)
		{
			return Frame;
		}

		// Non-humanoid actor: align Lookdev front to ActorTransform's +Y (MetaHuman/Lookdev convention;
		// exact (0, +1, 0) / (0, 0, +1) on identity actors while properly tracking rotated props).
		const FTransform ActorXf = TargetActor->GetActorTransform();
		Frame.Origin = ActorXf.GetLocation();
		Frame.UpAxis = ActorXf.TransformVectorNoScale(FVector::UpVector).GetSafeNormal();
		Frame.FwdAxis = ActorXf.TransformVectorNoScale(FVector::RightVector).GetSafeNormal();
		if (Frame.UpAxis.IsNearlyZero()) Frame.UpAxis = FVector::UpVector;
		Frame.FwdAxis -= Frame.UpAxis * FVector::DotProduct(Frame.FwdAxis, Frame.UpAxis);
		if (!Frame.FwdAxis.Normalize())
		{
			const FVector Ref = (FMath::Abs(Frame.UpAxis.Y) < 0.9) ? FVector::RightVector : FVector::ForwardVector;
			Frame.FwdAxis = (Ref - Frame.UpAxis * FVector::DotProduct(Ref, Frame.UpAxis)).GetSafeNormal();
		}
		Frame.LeftAxis = FVector::CrossProduct(Frame.FwdAxis, Frame.UpAxis).GetSafeNormal();
		return Frame;
	}

	// -------------------------------------------------------------------------
	// 4. Welded Spatial, Normal-Gated & 1D Solid-Winding Geometry Primitives
	// -------------------------------------------------------------------------

	FVector ClosestPointOnTriangle3D(
		const FVector& P,
		const FVector& A,
		const FVector& B,
		const FVector& C)
	{
		const FVector AB = B - A;
		const FVector AC = C - A;
		const FVector AP = P - A;
		const double D1 = FVector::DotProduct(AB, AP);
		const double D2 = FVector::DotProduct(AC, AP);
		if (D1 <= 0.0 && D2 <= 0.0) return A;

		const FVector BP = P - B;
		const double D3 = FVector::DotProduct(AB, BP);
		const double D4 = FVector::DotProduct(AC, BP);
		if (D3 >= 0.0 && D4 <= D3) return B;

		const double VC = D1 * D4 - D3 * D2;
		if (VC <= 0.0 && D1 >= 0.0 && D3 <= 0.0)
		{
			const double Denom = D1 - D3;
			const double V = (FMath::Abs(Denom) > 1.0e-12) ? (D1 / Denom) : 0.0;
			return A + AB * V;
		}

		const FVector CP = P - C;
		const double D5 = FVector::DotProduct(AB, CP);
		const double D6 = FVector::DotProduct(AC, CP);
		if (D6 >= 0.0 && D5 <= D6) return C;

		const double VB = D5 * D2 - D1 * D6;
		if (VB <= 0.0 && D2 >= 0.0 && D6 <= 0.0)
		{
			const double Denom = D2 - D6;
			const double W = (FMath::Abs(Denom) > 1.0e-12) ? (D2 / Denom) : 0.0;
			return A + AC * W;
		}

		const double VA = D3 * D6 - D5 * D4;
		if (VA <= 0.0 && (D4 - D3) >= 0.0 && (D5 - D6) >= 0.0)
		{
			const double Denom = (D4 - D3) + (D5 - D6);
			const double W = (FMath::Abs(Denom) > 1.0e-12) ? ((D4 - D3) / Denom) : 0.0;
			return B + (C - B) * W;
		}

		const double Sum = VA + VB + VC;
		if (FMath::Abs(Sum) <= 1.0e-12) return A;
		const double Inv = 1.0 / Sum;
		return A + AB * (VB * Inv) + AC * (VC * Inv);
	}

	void BuildWeldedVertexClusters27(
		const TArray<FVector>& Positions,
		const TBitArray<>* OptionalValidMask,
		double WeldTolCm,
		TArray<int32>& OutVertToCanon,
		TArray<FVector>& OutCanonPositions)
	{
		const int32 NumV = Positions.Num();
		OutVertToCanon.Init(INDEX_NONE, NumV);
		OutCanonPositions.Reset();
		if (NumV == 0) return;

		const double SafeTol = FMath::Max(WeldTolCm, 1.0e-4);
		const double TolSq = SafeTol * SafeTol;
		const double CellCm = SafeTol * 2.0; // Guarantees every point within WeldTolCm falls inside the 27-cell neighborhood
		const double InvCell = 1.0 / CellCm;

		TMap<FInt64Vector, TArray<int32, TInlineAllocator<4>>> CellBuckets;
		CellBuckets.Reserve(NumV);
		OutCanonPositions.Reserve(NumV);

		for (int32 v = 0; v < NumV; ++v)
		{
			if (OptionalValidMask && OptionalValidMask->IsValidIndex(v) && !(*OptionalValidMask)[v]) continue;
			const FVector& P = Positions[v];
			if (P.ContainsNaN() || !FMath::IsFinite(P.X) || !FMath::IsFinite(P.Y) || !FMath::IsFinite(P.Z)) continue;

			const FInt64Vector Base(
				FMath::FloorToInt64(P.X * InvCell),
				FMath::FloorToInt64(P.Y * InvCell),
				FMath::FloorToInt64(P.Z * InvCell));

			int32 FoundCanon = INDEX_NONE;
			double BestD2 = TolSq;
			for (int64 dz = -1; dz <= 1; ++dz)
			{
				for (int64 dy = -1; dy <= 1; ++dy)
				{
					for (int64 dx = -1; dx <= 1; ++dx)
					{
						if (const auto* Bucket = CellBuckets.Find(FInt64Vector(Base.X + dx, Base.Y + dy, Base.Z + dz)))
						{
							for (int32 Cand : *Bucket)
							{
								const double D2 = FVector::DistSquared(P, OutCanonPositions[Cand]);
								if (D2 <= BestD2)
								{
									BestD2 = D2;
									FoundCanon = Cand;
								}
							}
						}
					}
				}
			}

			if (FoundCanon == INDEX_NONE)
			{
				FoundCanon = OutCanonPositions.Add(P);
				CellBuckets.FindOrAdd(Base).Add(FoundCanon);
			}
			OutVertToCanon[v] = FoundCanon;
		}
	}

	void FNormalGatedPointCloud::Build(
		const TArray<FVector>& InPoints,
		const TArray<FVector>& InNormals,
		double InCellSizeCm)
	{
		Points = InPoints;
		Normals = InNormals;
		Origin = (Points.Num() > 0) ? Points[0] : FVector::ZeroVector;
		CellSizeCm = FMath::Max(InCellSizeCm, 0.5);
		Cells.Reset();
		Cells.Reserve(Points.Num());
		for (int32 i = 0; i < Points.Num(); ++i)
		{
			const FVector& P = Points[i];
			if (P.ContainsNaN() || !FMath::IsFinite(P.X) || !FMath::IsFinite(P.Y) || !FMath::IsFinite(P.Z)) continue;
			Cells.FindOrAdd(ToCell(P)).Add(i);
		}
	}

	FInt64Vector FNormalGatedPointCloud::ToCell(const FVector& P) const
	{
		return FInt64Vector(
			FMath::FloorToInt64((P.X - Origin.X) / CellSizeCm),
			FMath::FloorToInt64((P.Y - Origin.Y) / CellSizeCm),
			FMath::FloorToInt64((P.Z - Origin.Z) / CellSizeCm));
	}

	int32 FNormalGatedPointCloud::QueryNearestIndex(
		const FVector& Q,
		double& OutDistCm,
		int32 MaxRadius,
		const FVector* OptionalTargetNormal,
		ENearestNormalPolicy Policy,
		double MinSameHemisphereDot) const
	{
		OutDistCm = 0.0;
		if (Points.Num() == 0 || Q.ContainsNaN() || !FMath::IsFinite(Q.X) || !FMath::IsFinite(Q.Y) || !FMath::IsFinite(Q.Z))
		{
			return INDEX_NONE;
		}

		const FInt64Vector Base = ToCell(Q);
		const bool bHasValidQueryN = (Policy != ENearestNormalPolicy::ClosestEuclidean &&
			OptionalTargetNormal != nullptr &&
			!OptionalTargetNormal->ContainsNaN() &&
			!OptionalTargetNormal->IsNearlyZero() &&
			Normals.Num() == Points.Num());
		const FVector TargetNorm = bHasValidQueryN ? OptionalTargetNormal->GetSafeNormal() : FVector::ZeroVector;
		constexpr double CoLocatedDistTolCm = 1.0e-3; // 0.01 mm linear distance band

		double BestD2 = DBL_MAX;
		double BestDist = DBL_MAX;
		double BestAbsDot = -1.0;
		double BestSignedDot = -2.0;
		int32 BestIdx = INDEX_NONE;

		double SameHemiBestD2 = DBL_MAX;
		double SameHemiBestDist = DBL_MAX;
		double SameHemiBestSignedDot = -2.0;
		int32 SameHemiBestIdx = INDEX_NONE;

		const bool bPreferSameHemi = (bHasValidQueryN && Policy == ENearestNormalPolicy::SameHemispherePreferred);

		auto ConsiderCandidate = [&](int32 Idx)
		{
			const double D2 = FVector::DistSquared(Q, Points[Idx]);
			if (!FMath::IsFinite(D2)) return;

			if (!bHasValidQueryN)
			{
				if (D2 < BestD2)
				{
					BestD2 = D2;
					BestDist = FMath::Sqrt(D2);
					BestIdx = Idx;
				}
				return;
			}

			const double Dist = FMath::Sqrt(D2);
			const FVector& CandN = Normals[Idx];
			const bool bHasValidCandN = (!CandN.ContainsNaN() && !CandN.IsNearlyZero());
			const double SignedDot = bHasValidCandN
				? FMath::Clamp(FVector::DotProduct(CandN.GetSafeNormal(), TargetNorm), -1.0, 1.0)
				: -1.5;

			if (bPreferSameHemi)
			{
				if (bHasValidCandN && SignedDot >= MinSameHemisphereDot)
				{
					if (SameHemiBestIdx == INDEX_NONE || Dist + CoLocatedDistTolCm < SameHemiBestDist ||
						(FMath::Abs(Dist - SameHemiBestDist) <= CoLocatedDistTolCm &&
							(SignedDot > SameHemiBestSignedDot + 1.0e-4 ||
								(FMath::Abs(SignedDot - SameHemiBestSignedDot) <= 1.0e-4 && D2 < SameHemiBestD2))))
					{
						SameHemiBestD2 = D2;
						SameHemiBestDist = Dist;
						SameHemiBestSignedDot = SignedDot;
						SameHemiBestIdx = Idx;
					}
				}
				// Also track unconstrained fallback in case no same-hemisphere match exists (e.g., genuinely inverted face)
				if (BestIdx == INDEX_NONE || Dist + CoLocatedDistTolCm < BestDist ||
					(FMath::Abs(Dist - BestDist) <= CoLocatedDistTolCm && SignedDot > BestSignedDot + 1.0e-4))
				{
					BestD2 = D2;
					BestDist = Dist;
					BestSignedDot = SignedDot;
					BestIdx = Idx;
				}
				return;
			}

			// CollinearCoLocatedTieBreak: preserve 180-deg folded-triangle matching on hard-edged meshes
			const double AbsDot = bHasValidCandN ? FMath::Abs(SignedDot) : -1.0;
			if (BestIdx == INDEX_NONE || Dist + CoLocatedDistTolCm < BestDist)
			{
				BestD2 = D2;
				BestDist = Dist;
				BestAbsDot = AbsDot;
				BestSignedDot = SignedDot;
				BestIdx = Idx;
			}
			else if (FMath::Abs(Dist - BestDist) <= CoLocatedDistTolCm)
			{
				const bool bBetterAlign =
					(AbsDot > BestAbsDot + 1.0e-4) ||
					(FMath::Abs(AbsDot - BestAbsDot) <= 1.0e-4 &&
						(SignedDot > BestSignedDot + 1.0e-4 ||
							(FMath::Abs(SignedDot - BestSignedDot) <= 1.0e-4 && D2 < BestD2)));
				if (bBetterAlign)
				{
					BestD2 = D2;
					BestDist = Dist;
					BestAbsDot = AbsDot;
					BestSignedDot = SignedDot;
					BestIdx = Idx;
				}
			}
		};

		for (int32 r = 0; r <= MaxRadius; ++r)
		{
			for (int32 dz = -r; dz <= r; ++dz)
			{
				for (int32 dy = -r; dy <= r; ++dy)
				{
					for (int32 dx = -r; dx <= r; ++dx)
					{
						if (r > 0 && FMath::Abs(dx) != r && FMath::Abs(dy) != r && FMath::Abs(dz) != r) continue;
						if (const TArray<int32>* Bucket = Cells.Find(FInt64Vector(Base.X + dx, Base.Y + dy, Base.Z + dz)))
						{
							for (int32 Idx : *Bucket)
							{
								ConsiderCandidate(Idx);
							}
						}
					}
				}
			}
			const double Bound = FMath::Max(0.0, static_cast<double>(r) * CellSizeCm);
			if (bPreferSameHemi)
			{
				if (SameHemiBestIdx != INDEX_NONE && r >= 1 && (SameHemiBestDist + CoLocatedDistTolCm) <= Bound) break;
			}
			else if (BestIdx != INDEX_NONE && (!bHasValidQueryN || r >= 1) && (BestDist + CoLocatedDistTolCm) <= Bound)
			{
				break;
			}
		}

		const double MaxBound = FMath::Max(0.0, static_cast<double>(MaxRadius) * CellSizeCm);
		const bool bNeedGlobalFallback = bPreferSameHemi
			? (SameHemiBestIdx == INDEX_NONE || (SameHemiBestDist + CoLocatedDistTolCm) > MaxBound)
			: (BestIdx == INDEX_NONE || (BestDist + CoLocatedDistTolCm) > MaxBound);
		if (bNeedGlobalFallback)
		{
			for (int32 i = 0; i < Points.Num(); ++i)
			{
				ConsiderCandidate(i);
			}
		}

		if (bPreferSameHemi && SameHemiBestIdx != INDEX_NONE)
		{
			// Never jump > 5 mm across a closed mesh when Q sits directly co-located (<= 0.5 mm) on an opposing-normal
			// baseline/cache vertex (preserves 180-deg inverted-normal error reporting on closed meshes while still
			// blocking cross-gap jumps on displaced surfaces where BestDist > 0.5 mm!).
			const bool bCoLocatedInvertedInPlace = (BestIdx != INDEX_NONE && BestDist <= 0.05 && SameHemiBestDist > 0.50);
			if (!bCoLocatedInvertedInPlace)
			{
				OutDistCm = SameHemiBestDist;
				return SameHemiBestIdx;
			}
		}
		OutDistCm = (BestIdx != INDEX_NONE) ? BestDist : 0.0;
		return BestIdx;
	}

	bool ConfirmInteriorPointBySignedRayWinding(
		const FVector& QueryPt,
		const FVector& UnitRayDir,
		double MaxRayDistCm,
		TArrayView<const int32> CandidateTriIndices,
		const TFunctionRef<bool(int32 TriIdx, FVector& OutP0, FVector& OutP1, FVector& OutP2, FVector& OutUnitNormal)>& GetTriangleFn)
	{
		if (CandidateTriIndices.Num() == 0 || MaxRayDistCm <= 1.0e-4 || UnitRayDir.IsNearlyZero())
		{
			return false;
		}

		struct FRayCross
		{
			double SParam = 0.0;
			double FacingDot = 0.0; // > 0 = exit outward, < 0 = enter inward
			FVector V0 = FVector::ZeroVector;
			FVector V1 = FVector::ZeroVector;
			FVector V2 = FVector::ZeroVector;
		};
		TArray<FRayCross, TInlineAllocator<16>> Crossings;

		for (int32 TriIdx : CandidateTriIndices)
		{
			FVector P0, P1, P2, TriN;
			if (!GetTriangleFn(TriIdx, P0, P1, P2, TriN)) continue;
			if (TriN.IsNearlyZero()) continue;

			// Moller-Trumbore ray-triangle intersection along QueryPt + s * UnitRayDir
			const FVector E1 = P1 - P0;
			const FVector E2 = P2 - P0;
			const FVector H = FVector::CrossProduct(UnitRayDir, E2);
			const double Det = FVector::DotProduct(E1, H);
			if (FMath::Abs(Det) < 1.0e-9) continue;

			const double InvDet = 1.0 / Det;
			const FVector S = QueryPt - P0;
			const double U = InvDet * FVector::DotProduct(S, H);
			if (U < -1.0e-4 || U > 1.0 + 1.0e-4) continue;

			const FVector Qv = FVector::CrossProduct(S, E1);
			const double V = InvDet * FVector::DotProduct(UnitRayDir, Qv);
			if (V < -1.0e-4 || U + V > 1.0 + 1.0e-4) continue;

			const double T = InvDet * FVector::DotProduct(E2, Qv);
			if (T <= 1.0e-4 || T > MaxRayDistCm) continue;

			const double FDot = FVector::DotProduct(TriN, UnitRayDir);
			if (FMath::Abs(FDot) < 1.0e-4) continue;

			Crossings.Add({ T, FDot, P0, P1, P2 });
		}

		if (Crossings.Num() == 0)
		{
			return false;
		}

		// Strict weak ordering on SParam
		Crossings.Sort([](const FRayCross& A, const FRayCross& B)
		{
			if (A.SParam != B.SParam) return A.SParam < B.SParam;
			return A.FacingDot > B.FacingDot;
		});

		constexpr double kClusterGapCm = 0.01;        // 0.1 mm coincident seam cluster
		constexpr double kSeamVertTolSq = 0.03 * 0.03; // 0.3 mm UV-seam shared-vertex tolerance
		auto TrisShare3DVertex = [&](const FRayCross& A, const FRayCross& B) -> bool
		{
			const FVector VA[3] = { A.V0, A.V1, A.V2 };
			const FVector VB[3] = { B.V0, B.V1, B.V2 };
			for (int32 i = 0; i < 3; ++i)
			{
				for (int32 j = 0; j < 3; ++j)
				{
					if (FVector::DistSquared(VA[i], VB[j]) <= kSeamVertTolSq) return true;
				}
			}
			return false;
		};

		int32 RunningNetExits = 0;
		int32 MaxPrefixNetExits = 0;
		int32 i = 0;
		while (i < Crossings.Num())
		{
			int32 j = i + 1;
			while (j < Crossings.Num() && (Crossings[j].SParam - Crossings[i].SParam) <= kClusterGapCm)
			{
				++j;
			}

			bool bHasExit = false;
			bool bHasEnter = false;
			bool bAnyExitDeep = false;
			bool bAnyEnterDeep = false;
			for (int32 k = i; k < j; ++k)
			{
				if (Crossings[k].FacingDot > 0.0)
				{
					bHasExit = true;
					if (Crossings[k].FacingDot > 0.25) bAnyExitDeep = true;
				}
				else
				{
					bHasEnter = true;
					if (Crossings[k].FacingDot < -0.25) bAnyEnterDeep = true;
				}
			}

			int32 Delta = 0;
			if (bHasExit && bHasEnter)
			{
				// Cancel grazing silhouette-fan crossings sharing a 3D vertex; keep genuine thin-wall exit+enter pairs neutral (0)
				bool bSharesVert = false;
				for (int32 a = i; a < j && !bSharesVert; ++a)
				{
					if (Crossings[a].FacingDot <= 0.0) continue;
					for (int32 b = i; b < j; ++b)
					{
						if (Crossings[b].FacingDot >= 0.0) continue;
						if (TrisShare3DVertex(Crossings[a], Crossings[b]))
						{
							bSharesVert = true;
							break;
						}
					}
				}
				const bool bDistinctSeparation = (Crossings[j - 1].SParam - Crossings[i].SParam) > 1.0e-5;
				if (!bSharesVert && bDistinctSeparation && (bAnyExitDeep || bAnyEnterDeep))
				{
					// Distinct non-shared opposite-facing faces separated by > 0.0001 mm: apply earliest crossing sign first,
					// then opposite crossing (order matters for MaxPrefix!)
					const int32 FirstSign = (Crossings[i].FacingDot > 0.0) ? 1 : -1;
					RunningNetExits += FirstSign;
					MaxPrefixNetExits = FMath::Max(MaxPrefixNetExits, RunningNetExits);
					RunningNetExits -= FirstSign;
					MaxPrefixNetExits = FMath::Max(MaxPrefixNetExits, RunningNetExits);
					i = j;
					continue;
				}
				Delta = 0;
			}
			else if (bHasExit)
			{
				Delta = 1;
			}
			else if (bHasEnter)
			{
				Delta = -1;
			}

			RunningNetExits += Delta;
			MaxPrefixNetExits = FMath::Max(MaxPrefixNetExits, RunningNetExits);
			i = j;
		}

		return MaxPrefixNetExits >= 1;
	}

	static bool HasAlphaToken(const FString& LowerText, const TCHAR* Token)
	{
		const int32 TokLen = FCString::Strlen(Token);
		if (TokLen <= 0 || LowerText.Len() < TokLen) return false;
		int32 Pos = 0;
		while (Pos <= LowerText.Len() - TokLen)
		{
			const int32 Found = LowerText.Find(Token, ESearchCase::CaseSensitive, ESearchDir::FromStart, Pos);
			if (Found == INDEX_NONE) return false;
			const bool bLeftOk = (Found == 0) || !FChar::IsAlpha(LowerText[Found - 1]);
			const bool bRightOk = (Found + TokLen >= LowerText.Len()) || !FChar::IsAlpha(LowerText[Found + TokLen]);
			if (bLeftOk && bRightOk) return true;
			Pos = Found + 1;
		}
		return false;
	}

	USkinnedMeshComponent* FindCompanionFaceSkinnedComponent(const UPrimitiveComponent* BodyComponent)
	{
		if (!IsValid(BodyComponent) || !BodyComponent->GetOwner())
		{
			return nullptr;
		}
		TArray<UPrimitiveComponent*> Prims;
		CollectActorHierarchyPrimitiveComponents(BodyComponent->GetOwner(), Prims, /*bIncludeAttachedChildActors=*/true);
		USkinnedMeshComponent* Best = nullptr;
		int32 MatchCount = 0;
		for (UPrimitiveComponent* P : Prims)
		{
			USkinnedMeshComponent* Sk = Cast<USkinnedMeshComponent>(P);
			if (!IsValid(Sk) || Sk == BodyComponent || !Sk->IsVisible() || !Sk->GetSkinnedAsset()) continue;
			if (Sk->ComponentHasTag(TEXT("PP_Internal_IKRetargetSource"))) continue;
			const FString Low = (Sk->GetName() + TEXT(" ") + Sk->GetSkinnedAsset()->GetName()).ToLower();
			if (HasAlphaToken(Low, TEXT("face")) || HasAlphaToken(Low, TEXT("head")))
			{
				if (!Low.Contains(TEXT("hair")) && !Low.Contains(TEXT("groom")) &&
					!Low.Contains(TEXT("eyelash")) && !Low.Contains(TEXT("eyebrow")) &&
					!Low.Contains(TEXT("beard")) && !Low.Contains(TEXT("mustache")) &&
					!Low.Contains(TEXT("fuzz")) && !Low.Contains(TEXT("helmet")) &&
					!Low.Contains(TEXT("hat")) && !Low.Contains(TEXT("mask")) &&
					!Low.Contains(TEXT("headband")) && !Low.Contains(TEXT("headscarf")) &&
					!Low.Contains(TEXT("headgear")) && !Low.Contains(TEXT("headpiece")) &&
					!Low.Contains(TEXT("faceplate")) && !Low.Contains(TEXT("surface")))
				{
					Best = Sk;
					++MatchCount;
				}
			}
		}
		return (MatchCount == 1) ? Best : nullptr;
	}

	USkinnedMeshComponent* FindCompanionBodySkinnedComponent(const UPrimitiveComponent* GarmentComponent)
	{
		if (!IsValid(GarmentComponent))
		{
			return nullptr;
		}
		if (const USkinnedMeshComponent* Skinned = Cast<USkinnedMeshComponent>(GarmentComponent))
		{
			if (USkinnedMeshComponent* Leader = Skinned->LeaderPoseComponent.Get();
				IsValid(Leader) && Leader != GarmentComponent && Leader->GetSkinnedAsset() != nullptr)
			{
				return Leader;
			}
		}
		if (const USkeletalMeshComponent* Skel = Cast<USkeletalMeshComponent>(GarmentComponent))
		{
			const TArray<FClothCollisionSource>& Sources = Skel->GetClothCollisionSources();
			USkinnedMeshComponent* UniqueSrc = nullptr;
			for (const FClothCollisionSource& Src : Sources)
			{
				USkeletalMeshComponent* SrcComp = Src.SourceComponent.Get();
				if (IsValid(SrcComp) && SrcComp != GarmentComponent && SrcComp->GetSkinnedAsset() != nullptr)
				{
					if (UniqueSrc == nullptr)
					{
						UniqueSrc = SrcComp;
					}
					else if (UniqueSrc != SrcComp)
					{
						UniqueSrc = nullptr;
						break;
					}
				}
			}
			if (UniqueSrc != nullptr)
			{
				return UniqueSrc;
			}
		}
		if (AActor* Owner = GarmentComponent->GetOwner())
		{
			TArray<UPrimitiveComponent*> Prims;
			CollectActorHierarchyPrimitiveComponents(Owner, Prims, /*bIncludeAttachedChildActors=*/true);
			USkinnedMeshComponent* Best = nullptr;
			int32 MatchCount = 0;
			for (UPrimitiveComponent* P : Prims)
			{
				USkinnedMeshComponent* Sk = Cast<USkinnedMeshComponent>(P);
				if (!IsValid(Sk) || Sk == GarmentComponent || !Sk->IsVisible() || !Sk->GetSkinnedAsset()) continue;
				if (Sk->ComponentHasTag(TEXT("PP_Internal_IKRetargetSource"))) continue;
				const FString Low = (Sk->GetName() + TEXT(" ") + Sk->GetSkinnedAsset()->GetName()).ToLower();
				if (HasAlphaToken(Low, TEXT("body")) &&
					!Low.Contains(TEXT("cloth")) && !Low.Contains(TEXT("outfit")) &&
					!Low.Contains(TEXT("garment")) && !Low.Contains(TEXT("tunic")) &&
					!Low.Contains(TEXT("dress")) && !Low.Contains(TEXT("shirt")) &&
					!Low.Contains(TEXT("armor")) && !Low.Contains(TEXT("suit")))
				{
					Best = Sk;
					++MatchCount;
				}
			}
			if (MatchCount == 1)
			{
				return Best;
			}
		}
		return nullptr;
	}

	USkeletalMeshComponent* ResolveExternalAnimationDriverComponent(
		USkeletalMeshComponent* BodyComp,
		USkeletalMeshComponent* OptionalExplicitDriver,
		TArray<USkeletalMeshComponent*>* OutIntermediateAnimComps)
	{
		if (OutIntermediateAnimComps)
		{
			OutIntermediateAnimComps->Reset();
		}
		if (!IsValid(BodyComp))
		{
			return nullptr;
		}
		UWorld* BodyWorld = BodyComp->GetWorld();
		auto IsValidDriverComp = [&](const USkeletalMeshComponent* Cand) -> bool
		{
			return IsValid(Cand) &&
				!Cand->IsTemplate() &&
				Cand->IsRegistered() &&
				Cand->GetSkeletalMeshAsset() != nullptr &&
				BodyWorld != nullptr &&
				Cand->GetWorld() == BodyWorld;
		};

		// Single-hop discovery of a unique external SourceMeshComponent on TargetComp's AnimBP (IKRetarget / CopyPoseFromMesh).
		auto FindDirectAnimBpSource = [&](USkeletalMeshComponent* TargetComp) -> USkeletalMeshComponent*
		{
			if (!IsValid(TargetComp) || TargetComp->GetAnimationMode() != EAnimationMode::AnimationBlueprint)
			{
				return nullptr;
			}
			TArray<const UObject*, TInlineAllocator<8>> AnimObjectsToScan;
			if (const UAnimInstance* MainInst = TargetComp->GetAnimInstance(); IsValid(MainInst))
			{
				AnimObjectsToScan.Add(MainInst);
			}
			PRAGMA_DISABLE_DEPRECATION_WARNINGS
			for (const UAnimInstance* LinkedInst : AsConst(*TargetComp).GetLinkedAnimInstances())
			{
				if (IsValid(LinkedInst))
				{
					AnimObjectsToScan.AddUnique(LinkedInst);
				}
			}
			PRAGMA_ENABLE_DEPRECATION_WARNINGS
			if (AnimObjectsToScan.Num() == 0 && TargetComp->GetAnimClass() != nullptr)
			{
				if (const UObject* CdoObj = TargetComp->GetAnimClass()->GetDefaultObject(); IsValid(CdoObj))
				{
					AnimObjectsToScan.Add(CdoObj);
				}
			}

			TArray<USkeletalMeshComponent*, TInlineAllocator<4>> Candidates;
			auto ConsiderCand = [&](USkeletalMeshComponent* RawCand)
			{
				if (IsValidDriverComp(RawCand) && RawCand != TargetComp)
				{
					Candidates.AddUnique(RawCand);
				}
			};
			auto FindAttachedParentSkelDriver = [&]() -> USkeletalMeshComponent*
			{
				for (USceneComponent* Parent = TargetComp->GetAttachParent(); IsValid(Parent); Parent = Parent->GetAttachParent())
				{
					if (USkeletalMeshComponent* ParentSkel = Cast<USkeletalMeshComponent>(Parent);
						ParentSkel != TargetComp && IsValidDriverComp(ParentSkel))
					{
						return ParentSkel;
					}
				}
				return nullptr;
			};

			auto ScanContainerForSourceMesh = [&](const UStruct* StructType, const void* ContainerPtr)
			{
				if (!StructType || !ContainerPtr) return;

				int64 RetargetFromVal = -1;
				bool bUseAttachedParent = false;
				bool bFoundExplicitSourceProp = false;
				bool bFoundNonNullSourceOnStruct = false;

				for (TFieldIterator<FProperty> It(StructType, EFieldIteratorFlags::IncludeSuper); It; ++It)
				{
					const FProperty* Prop = *It;
					const FString PropName = Prop->GetName();
					if (PropName.Equals(TEXT("RetargetFrom"), ESearchCase::IgnoreCase))
					{
						if (const FEnumProperty* EnumProp = CastField<FEnumProperty>(Prop))
						{
							if (const FNumericProperty* Under = EnumProp->GetUnderlyingProperty())
							{
								RetargetFromVal = Under->GetSignedIntPropertyValue(Prop->ContainerPtrToValuePtr<void>(ContainerPtr));
							}
						}
						else if (const FByteProperty* ByteProp = CastField<FByteProperty>(Prop))
						{
							RetargetFromVal = static_cast<int64>(ByteProp->GetPropertyValue_InContainer(ContainerPtr));
						}
					}
					else if (PropName.Equals(TEXT("bUseAttachedParent"), ESearchCase::IgnoreCase))
					{
						if (const FBoolProperty* BoolProp = CastField<FBoolProperty>(Prop))
						{
							bUseAttachedParent = BoolProp->GetPropertyValue_InContainer(ContainerPtr);
						}
					}
				}

				// UE 5.9 AnimNode_RetargetPoseFromMesh: SourcePosePin (2) ignores SourceMeshComponent completely.
				if (RetargetFromVal == 2)
				{
					return;
				}

				for (TFieldIterator<FProperty> It(StructType, EFieldIteratorFlags::IncludeSuper); It; ++It)
				{
					const FProperty* Prop = *It;
					const FString PropName = Prop->GetName();
					if (!PropName.Equals(TEXT("SourceMeshComponent"), ESearchCase::IgnoreCase))
					{
						continue;
					}
					if (const FObjectPropertyBase* ObjProp = CastField<FObjectPropertyBase>(Prop))
					{
						bFoundExplicitSourceProp = true;
						for (int32 Elem = 0; Elem < ObjProp->ArrayDim; ++Elem)
						{
							UObject* ValObj = ObjProp->GetObjectPropertyValue(ObjProp->ContainerPtrToValuePtr<void>(ContainerPtr, Elem));
							if (USkeletalMeshComponent* SkelObj = Cast<USkeletalMeshComponent>(ValObj);
								IsValidDriverComp(SkelObj) && SkelObj != TargetComp)
							{
								bFoundNonNullSourceOnStruct = true;
								ConsiderCand(SkelObj);
							}
						}
					}
				}

				if (bFoundExplicitSourceProp && !bFoundNonNullSourceOnStruct && (RetargetFromVal == 0 || bUseAttachedParent))
				{
					ConsiderCand(FindAttachedParentSkelDriver());
				}
			};

			for (const UObject* AnimObj : AnimObjectsToScan)
			{
				ScanContainerForSourceMesh(AnimObj->GetClass(), AnimObj);
				for (TFieldIterator<FStructProperty> StructIt(AnimObj->GetClass(), EFieldIteratorFlags::IncludeSuper); StructIt; ++StructIt)
				{
					const FStructProperty* StructProp = *StructIt;
					if (!StructProp || !StructProp->Struct) continue;
					for (int32 Elem = 0; Elem < StructProp->ArrayDim; ++Elem)
					{
						const void* StructVal = StructProp->ContainerPtrToValuePtr<void>(AnimObj, Elem);
						ScanContainerForSourceMesh(StructProp->Struct, StructVal);
					}
				}
			}

			// Require a unique match so ambiguous multi-source blend graphs never silently pick index 0.
			return (Candidates.Num() == 1) ? Candidates[0] : nullptr;
		};

		// Transitively chase LeaderPoseComponent + AnimBP IKRetarget/CopyPoseFromMesh chains to the root driver
		// (cycle-guarded, max 8 hops) so multi-hop rigs (e.g. Garment -> CopyPose Body -> IKRetarget RootDriver)
		// scrub the true root driver without overwriting intermediate AnimBPs!
		TSet<const USkeletalMeshComponent*> Visited;
		TArray<USkeletalMeshComponent*, TInlineAllocator<8>> DownstreamToUpstreamIntermediates;
		USkeletalMeshComponent* Cur = IsValidDriverComp(OptionalExplicitDriver) ? OptionalExplicitDriver : BodyComp;
		if (Cur != BodyComp)
		{
			Visited.Add(BodyComp);
		}
		for (int32 Hop = 0; Hop < 8 && IsValid(Cur); ++Hop)
		{
			Visited.Add(Cur);
			// Chase any LeaderPoseComponent first (UE 5.9 skips SingleNode eval on followers!)
			if (USkeletalMeshComponent* Leader = Cast<USkeletalMeshComponent>(Cur->LeaderPoseComponent.Get());
				IsValidDriverComp(Leader) && !Visited.Contains(Leader))
			{
				Cur = Leader;
				continue;
			}
			USkeletalMeshComponent* UpstreamSrc = FindDirectAnimBpSource(Cur);
			if (IsValidDriverComp(UpstreamSrc) && !Visited.Contains(UpstreamSrc))
			{
				if (Cur != BodyComp)
				{
					DownstreamToUpstreamIntermediates.AddUnique(Cur);
				}
				Cur = UpstreamSrc;
				continue;
			}
			break;
		}

		if (OutIntermediateAnimComps && DownstreamToUpstreamIntermediates.Num() > 0)
		{
			// Reverse to upstream-to-downstream tick order: RootDriver -> Interm[0] -> ... -> BodyComp
			for (int32 i = DownstreamToUpstreamIntermediates.Num() - 1; i >= 0; --i)
			{
				OutIntermediateAnimComps->Add(DownstreamToUpstreamIntermediates[i]);
			}
		}

		return IsValid(Cur) ? Cur : BodyComp;
	}

	int32 TickActorNonSkeletalHelperComponents(
		AActor* OwnerActor,
		float SubDt,
		const TArray<const UActorComponent*>* OptionalExcluded)
	{
		if (!IsValid(OwnerActor) || SubDt <= 0.0f)
		{
			return 0;
		}
		UWorld* ActorWorld = OwnerActor->GetWorld();
		const bool bIsGameWorld = (ActorWorld != nullptr && ActorWorld->IsGameWorld());
		TArray<TWeakObjectPtr<UActorComponent>> Candidates;
		for (UActorComponent* Comp : OwnerActor->GetComponents())
		{
			if (!IsValid(Comp) || Comp->IsA<USceneComponent>()) continue;
			if (!Comp->IsRegistered() || !Comp->IsActive()) continue;
			if (!Comp->PrimaryComponentTick.bCanEverTick || !Comp->IsComponentTickEnabled()) continue;
			if (OptionalExcluded && OptionalExcluded->Contains(Comp)) continue;

			const UClass* Cls = Comp->GetClass();
			if (!Cls) continue;
			// In game/PIE worlds require BeginPlay(); in Editor worlds require bTickInEditor so we never invoke
			// ReceiveTick / latent actions on uninitialized Blueprint runtime components!
			if (bIsGameWorld ? !Comp->HasBegunPlay() : !Comp->bTickInEditor)
			{
				continue;
			}
			const FString ClsName = Cls->GetName().ToLower();
			const FString PkgName = Cls->GetPackage() ? Cls->GetPackage()->GetName().ToLower() : FString();
			// Skip gameplay/AI/movement/input/audio/UI/network/sequencer/LOD-sync components; tick only physics/cloth/rig/deformer helpers.
			if (PkgName.Contains(TEXT("aimodule")) || PkgName.Contains(TEXT("navigationsystem")) ||
				PkgName.Contains(TEXT("moviescene")) || PkgName.Contains(TEXT("umg")) ||
				PkgName.Contains(TEXT("mediaassets")) || PkgName.Contains(TEXT("gameplayabilities")) ||
				PkgName.Contains(TEXT("enhancedinput")) || PkgName.Contains(TEXT("chaosvehicles")))
			{
				continue;
			}
			if (ClsName.Contains(TEXT("movement")) || ClsName.Contains(TEXT("input")) ||
				ClsName.Contains(TEXT("timeline")) || ClsName.Contains(TEXT("ability")) ||
				ClsName.Contains(TEXT("audio")) || ClsName.Contains(TEXT("widget")) ||
				ClsName.Contains(TEXT("replication")) || ClsName.Contains(TEXT("network")) ||
				ClsName.Contains(TEXT("controller")) || ClsName.Contains(TEXT("camera")) ||
				ClsName.Contains(TEXT("lodsync")) || ClsName.Contains(TEXT("behavior")) ||
				ClsName.Contains(TEXT("blackboard")) || ClsName.Contains(TEXT("statetree")) ||
				ClsName.Contains(TEXT("trigger")) || ClsName.Contains(TEXT("nav")))
			{
				continue;
			}
			const bool bLooksLikeSimHelper =
				ClsName.Contains(TEXT("physics")) || ClsName.Contains(TEXT("softbody")) ||
				ClsName.Contains(TEXT("cloth")) || ClsName.Contains(TEXT("deformer")) ||
				ClsName.Contains(TEXT("morph")) || ClsName.Contains(TEXT("jiggle")) ||
				ClsName.Contains(TEXT("spring")) || ClsName.Contains(TEXT("dynamics")) ||
				ClsName.Contains(TEXT("muscle")) || ClsName.Contains(TEXT("controlrig")) ||
				ClsName.Contains(TEXT("riglogic")) || HasAlphaToken(ClsName, TEXT("rig"));
			if (!bLooksLikeSimHelper)
			{
				continue;
			}
			Candidates.Add(Comp);
		}

		int32 TickedCount = 0;
		for (const TWeakObjectPtr<UActorComponent>& WeakComp : Candidates)
		{
			if (UActorComponent* Comp = WeakComp.Get(); IsValid(Comp) && Comp->IsRegistered())
			{
				Comp->TickComponent(SubDt, LEVELTICK_All, &Comp->PrimaryComponentTick);
				++TickedCount;
			}
		}
		return TickedCount;
	}

	bool DispatchAndReadBodyBeforeGarmentGpuGeometry(
		FCaptureSession& Session,
		UPrimitiveComponent* BodyComp,
		UPrimitiveComponent* GarmentComp,
		UPrimitiveComponent* OptionalFaceComp,
		const FActualGpuMeshReadbackData*& OutBodyGeom,
		const FActualGpuMeshReadbackData*& OutGarmentGeom,
		const FActualGpuMeshReadbackData** OutOptionalFaceGeom,
		bool bPrepareSession)
	{
		OutBodyGeom = nullptr;
		OutGarmentGeom = nullptr;
		if (OutOptionalFaceGeom)
		{
			*OutOptionalFaceGeom = nullptr;
		}
		if (!IsValid(BodyComp) || !IsValid(GarmentComp))
		{
			return false;
		}

		TWeakObjectPtr<UPrimitiveComponent> WeakBody(BodyComp);
		TWeakObjectPtr<UPrimitiveComponent> WeakGarment(GarmentComp);
		TWeakObjectPtr<UPrimitiveComponent> WeakFace(OptionalFaceComp);

		if (bPrepareSession)
		{
			TArray<UPrimitiveComponent*> Comps;
			Comps.Add(BodyComp);
			if (IsValid(OptionalFaceComp) && OptionalFaceComp != BodyComp && OptionalFaceComp != GarmentComp)
			{
				Comps.Add(OptionalFaceComp);
			}
			if (GarmentComp != BodyComp)
			{
				Comps.Add(GarmentComp);
			}
			Session.PrepareFrameForComponents(Comps);
		}

		if (!WeakBody.IsValid() || !WeakGarment.IsValid())
		{
			return false;
		}

		// Dispatch Body and Face FGPUSkinCache strictly BEFORE Garment so any FSceneViewExtension or
		// UMeshDeformer on Garment reading Body/Face VRAM sees fresh current-frame obstacle geometry!
		OutBodyGeom = Session.GetOrReadGeometry(WeakBody.Get());
		const FActualGpuMeshReadbackData* FaceGeom = nullptr;
		if (WeakFace.IsValid() && WeakFace.Get() != WeakBody.Get() && WeakFace.Get() != WeakGarment.Get())
		{
			FaceGeom = Session.GetOrReadGeometry(WeakFace.Get());
		}
		if (OutOptionalFaceGeom)
		{
			*OutOptionalFaceGeom = FaceGeom;
		}
		if (!WeakGarment.IsValid())
		{
			return false;
		}
		OutGarmentGeom = (WeakGarment.Get() == WeakBody.Get())
			? OutBodyGeom
			: Session.GetOrReadGeometry(WeakGarment.Get());

		return (OutBodyGeom != nullptr && OutGarmentGeom != nullptr);
	}
}

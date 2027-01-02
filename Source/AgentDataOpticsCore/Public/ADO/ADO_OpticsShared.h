// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Shared UE 5.9 pure-C++ Data Optics primitives (ZERO UHT macros):
//  1. Editor-world skeletal/cloth/morph/space-base synchronizers & RAII audit guard
//  2. Translucent / sheer / glass depth-proxy AOV merging (ortho & perspective)
//  3. Pose- & rig-invariant intrinsic skeleton/actor coordinate frames
//  4. 27-neighbor welded vertex clustering, normal-gated point cloud, & 1D signed-winding interior confirmation

#pragma once

#include "CoreMinimal.h"
#include "Components/SkinnedMeshComponent.h"
#include "ADO/ADO_Config.h"
#include "ADO/ADO_Types.h"

class AActor;
class ACameraActor;
class UActorComponent;
class FJsonObject;
class UAnimSequenceBase;
class UPrimitiveComponent;
class USkeletalMeshComponent;
class UWorld;

namespace ADO_NS
{
	class FCaptureSession;

	// -------------------------------------------------------------------------
	// 1. UE 5.9 Editor-World Skeletal / Cloth / Morph / Space-Base Synchronizers
	// -------------------------------------------------------------------------

	ADO_API bool GetSkelUpdateAnimationInEditor(const USkeletalMeshComponent* Comp);
	ADO_API void SetSkelUpdateAnimationInEditor(USkeletalMeshComponent* Comp, bool bValue);
	ADO_API bool GetSkelUpdateClothInEditor(const USkeletalMeshComponent* Comp);
	ADO_API void SetSkelUpdateClothInEditor(USkeletalMeshComponent* Comp, bool bValue);

	/**
	 * Returns a safe positive playback rate scale for Anim (|Anim->RateScale|), falling back cleanly to 1.0f
	 * whenever Anim is null, non-finite, or RateScale == 0.0f (never clamping 0.0f to 1e-3f).
	 */
	ADO_API float GetSafeAnimRateScale(const UAnimSequenceBase* Anim);

	/**
	 * Auto-discovers a unique visible sibling Face/Head USkinnedMeshComponent on BodyComponent's actor hierarchy
	 * (requiring MatchCount == 1 so ambiguous multi-head actors never silently pick index 0).
	 */
	ADO_API USkinnedMeshComponent* FindCompanionFaceSkinnedComponent(const UPrimitiveComponent* BodyComponent);

	/**
	 * Returns true when a material/slot name identifies a hidden internal MetaHuman slot (e.g. M_Hide / MID_M_Hide_*
	 * or companion-Face internal eye/lash/tearline/cartilage/saliva/teeth shells) that should not act as solid body
	 * skin collision geometry.
	 */
	ADO_API bool IsExcludedMetaHumanInternalSlotName(const FString& SlotOrMaterialName, bool bIsCompanionFaceMesh = true);

	/**
	 * Builds a per-render-vertex exclusion mask (true = hidden/excluded internal MetaHuman section such as M_Hide)
	 * honoring UE 5.9 FSkeletalMeshLODInfo::LODMaterialMap remapping.
	 */
	ADO_API bool BuildExcludedHiddenMaterialVertexMask(
		const UPrimitiveComponent* Comp,
		int32 ActiveLod,
		TBitArray<>& OutExcludedMask,
		bool bIsCompanionFaceMesh = true);

	/**
	 * Auto-discovers the underlying Body USkinnedMeshComponent for a modular GarmentComponent
	 * (checking LeaderPoseComponent, USkeletalMeshComponent::GetClothCollisionSources(), and unique sibling Body match).
	 */
	ADO_API USkinnedMeshComponent* FindCompanionBodySkinnedComponent(const UPrimitiveComponent* GarmentComponent);

	/**
	 * Resolves the root USkeletalMeshComponent that should be scrubbed in AnimationSingleNode mode when driving
	 * an explicit UAnimSequenceBase on BodyComp. Transitively follows LeaderPoseComponent and zero-link UE reflection
	 * over AnimInstance / LinkedAnimInstances / CDO (covering stock UE 5.9 FAnimNode_RetargetPoseFromMesh,
	 * FAnimNode_CopyPoseFromMesh, and custom C++ IK-retarget chains) so multi-hop rigs scrub the root driver rather
	 * than clobbering intermediate AnimBPs. Optionally outputs intermediate AnimationBlueprint components in
	 * upstream-to-downstream tick order via OutIntermediateAnimComps. Falls back to BodyComp.
	 */
	ADO_API USkeletalMeshComponent* ResolveExternalAnimationDriverComponent(
		USkeletalMeshComponent* BodyComp,
		USkeletalMeshComponent* OptionalExplicitDriver = nullptr,
		TArray<USkeletalMeshComponent*>* OutIntermediateAnimComps = nullptr);

	/**
	 * Safely ticks registered active non-scene helper UActorComponents on OwnerActor (e.g. physics/cloth/rig helper
	 * components that drive dynamic colliders or post-process data) while excluding gameplay/AI/movement/input/audio/UI
	 * components. Holds weak pointers across every TickComponent call.
	 */
	ADO_API int32 TickActorNonSkeletalHelperComponents(
		AActor* OwnerActor,
		float SubDt,
		const TArray<const UActorComponent*>* OptionalExcluded = nullptr);

	/**
	 * Prepares and dispatches Body (and optional Face) strictly BEFORE Garment inside Session so any UE 5.9
	 * FSceneViewExtension or UMeshDeformer on Garment reading Body/Face FGPUSkinCache VRAM always sees
	 * current-frame Body/Face geometry rather than stale previous-frame buffers.
	 */
	ADO_API bool DispatchAndReadBodyBeforeGarmentGpuGeometry(
		FCaptureSession& Session,
		UPrimitiveComponent* BodyComp,
		UPrimitiveComponent* GarmentComp,
		UPrimitiveComponent* OptionalFaceComp,
		const FActualGpuMeshReadbackData*& OutBodyGeom,
		const FActualGpuMeshReadbackData*& OutGarmentGeom,
		const FActualGpuMeshReadbackData** OutOptionalFaceGeom = nullptr,
		bool bPrepareSession = true);

	/**
	 * Finalizes bone transforms (flipping double-buffered space bases if dirty) BEFORE
	 * refreshing LeaderPoseComponent followers and marking render dynamic data dirty.
	 */
	ADO_API void FinalizeBoneTransformsAndRefreshFollowers(
		USkinnedMeshComponent* Comp,
		bool bMarkRenderDirty = true);

	/**
	 * Directly writes ComponentSpaceTransforms into Comp's editable buffer, marks
	 * bNeedToFlipSpaceBaseBuffers = true and flips cleanly across both WITH_EDITOR and
	 * !WITH_EDITOR builds, then refreshes LeaderPoseComponent followers.
	 */
	ADO_API bool WriteComponentSpaceTransformsAndRefreshFollowers(
		USkinnedMeshComponent* Comp,
		const TArray<FTransform>& NewTransforms);

	/**
	 * Rebuilds ActiveMorphTargets and MorphTargetWeights by merging AnimInstance / LinkedAnimInstances /
	 * PostProcessInstance curves FIRST, then overlaying LeaderPoseComponent and explicit SetMorphTarget
	 * curves STRICTLY LAST — preventing UE 5.9 RefreshBoneTransforms() -> RefreshCurves() from clobbering
	 * explicit morph weights or advancing animation time.
	 * When bAlsoRefreshLeaderFollowers is true, propagates updated morph curves to all USkeletalMeshComponent
	 * followers targeting Comp via LeaderPoseComponent.
	 */
	ADO_API void RefreshComponentMorphCurvesWithoutAnimEval(
		USkeletalMeshComponent* Comp,
		bool bAlsoRefreshLeaderFollowers = false,
		bool bFlushEndOfFrame = false);

	/**
	 * Synchronously ticks Chaos Cloth on Comp for Substeps * SubDt seconds with deterministic
	 * single-step timing (p.ChaosCloth.UseTimeStepSmoothing=0, p.ClothPhysics.WaitForParallelClothTask=0).
	 */
	ADO_API bool StepSkeletalClothSimulationSync(
		USkeletalMeshComponent* Comp,
		int32 Substeps,
		float SubDt);

	/**
	 * RAII guard that temporarily enables UChaosClothComponent::SetSimulateInEditor(true) on non-game
	 * Editor worlds via zero-link UE reflection and restores the prior flag on exit.
	 */
	class ADO_API FScopedChaosClothSimInEditorGuard
	{
	public:
		FScopedChaosClothSimInEditorGuard() = default;
		explicit FScopedChaosClothSimInEditorGuard(USkinnedMeshComponent* InComp);
		~FScopedChaosClothSimInEditorGuard();

		FScopedChaosClothSimInEditorGuard(const FScopedChaosClothSimInEditorGuard&) = delete;
		FScopedChaosClothSimInEditorGuard& operator=(const FScopedChaosClothSimInEditorGuard&) = delete;
		FScopedChaosClothSimInEditorGuard(FScopedChaosClothSimInEditorGuard&& Other) noexcept;
		FScopedChaosClothSimInEditorGuard& operator=(FScopedChaosClothSimInEditorGuard&& Other) noexcept;

		void Attach(USkinnedMeshComponent* InComp);
		void Restore();
		bool DidChangeSimInEditor() const { return bChangedSimInEditor; }
		USkinnedMeshComponent* GetComponent() const { return WeakComp.Get(); }

	private:
		TWeakObjectPtr<USkinnedMeshComponent> WeakComp;
		bool bAttached = false;
		bool bPrevSimInEditor = false;
		bool bChangedSimInEditor = false;
	};

	/**
	 * Synchronously ticks a UChaosClothComponent (Dataflow cloth) for SubDt seconds with deterministic
	 * single-step timing and Editor simulation guard (p.ClothPhysics.WaitForParallelClothTask=1).
	 */
	ADO_API bool StepChaosClothComponentSync(
		USkinnedMeshComponent* Comp,
		float SubDt);

	/**
	 * Stable-sorts a list of UPrimitiveComponents so underlying Body/Face skinned meshes dispatch GPU
	 * SkinCache VRAM strictly BEFORE Garments, Cloth, Groom, and GPU UMeshDeformer overlay components.
	 */
	ADO_API void SortComponentsBodyFaceFirst(TArray<UPrimitiveComponent*>& InOutComps);

	/**
	 * Teleports & resets live cloth particles on Comp (both USkeletalMeshComponent legacy cloth and
	 * reflection-detected UChaosClothComponent) back onto the currently restored skeletal pose so
	 * consecutive Data Optics lens calls never inherit stale mid-walk cloth velocity or displacement.
	 */
	ADO_API void ResetClothSimulationAfterPoseRestore(
		USkinnedMeshComponent* Comp,
		float SettleDt = 1.0f / 60.0f);

	/**
	 * Weak-pointer-safe helper that resets live cloth simulations across OwnerActor's component hierarchy
	 * (or FallbackComp when OwnerActor is null) after pose/morph restoration.
	 */
	ADO_API void ResetActorClothSimulationsAfterPoseRestore(
		AActor* OwnerActor,
		USkinnedMeshComponent* FallbackComp = nullptr,
		float SettleDt = 1.0f / 60.0f);

	struct FSkeletalAuditGuardOptions
	{
		bool bEnableEditorAnimation = true;
		bool bEnableEditorCloth = false;
		bool bSuppressNotifies = true;
		bool bDisableURO = true;
		bool bUnpauseAnims = true;
		bool bForceAlwaysTickPose = true;
		bool bForceEnableAnimation = false;
		bool bCreateTempClothActorsIfNeeded = false;
		bool bRecreateClothOnRestore = false;
	};

	/**
	 * RAII guard for UE 5.9 Editor/PIE skeletal & Chaos Cloth audit stepping.
	 * Snapshots and restores bUpdateAnimationInEditor, bUpdateClothInEditor, bSuppressNotifyEventDispatch,
	 * bEnableUpdateRateOptimizations, bPauseAnims, VisibilityBasedAnimTickOption, bWaitForParallelClothTask,
	 * and bEnableAnimation in exact UE 5.9 dependency order (restoring flags BEFORE RecreateClothingActors
	 * so transient Editor clothing actors are cleanly released).
	 *
	 * Callers that restore saved animation pose/timestamps should do so BEFORE this guard destructs
	 * (e.g., via an inner ON_SCOPE_EXIT declared after the guard) so the restore tick executes while
	 * bUpdateAnimationInEditor and bSuppressNotifyEventDispatch remain active.
	 */
	class ADO_API FScopedSkeletalAuditGuard
	{
	public:
		FScopedSkeletalAuditGuard() = default;
		explicit FScopedSkeletalAuditGuard(
			USkeletalMeshComponent* InComp,
			const FSkeletalAuditGuardOptions& InOptions = FSkeletalAuditGuardOptions());
		~FScopedSkeletalAuditGuard();

		FScopedSkeletalAuditGuard(const FScopedSkeletalAuditGuard&) = delete;
		FScopedSkeletalAuditGuard& operator=(const FScopedSkeletalAuditGuard&) = delete;
		FScopedSkeletalAuditGuard(FScopedSkeletalAuditGuard&& Other) noexcept;
		FScopedSkeletalAuditGuard& operator=(FScopedSkeletalAuditGuard&& Other) noexcept;

		void Attach(
			USkeletalMeshComponent* InComp,
			const FSkeletalAuditGuardOptions& InOptions = FSkeletalAuditGuardOptions());
		void Restore();

		bool IsAttached() const { return bAttached; }
		bool DidCreateTempClothActors() const { return bCreatedTempCloth; }
		bool GetPrevEnableAnimation() const { return bPrevEnableAnim; }
		bool GetPrevUpdateAnimationInEditor() const { return bPrevAnimInEditor; }
		bool GetPrevUpdateClothInEditor() const { return bPrevClothInEditor; }
		bool GetPrevSuppressNotifies() const { return bPrevSuppressNotifies; }
		bool GetPrevPauseAnims() const { return bPrevPauseAnims; }
		bool GetPrevEnableURO() const { return bPrevEnableURO; }
		EVisibilityBasedAnimTickOption GetPrevVisTick() const { return PrevVisTick; }

	private:
		TWeakObjectPtr<USkeletalMeshComponent> WeakComp;
		FSkeletalAuditGuardOptions Options;
		bool bAttached = false;
		bool bPrevEnableAnim = true;
		bool bPrevSuppressNotifies = false;
		bool bPrevEnableURO = false;
		bool bPrevPauseAnims = false;
		EVisibilityBasedAnimTickOption PrevVisTick = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
		bool bPrevWaitParallelCloth = false;
		bool bPrevAnimInEditor = false;
		bool bPrevClothInEditor = false;
		bool bCreatedTempCloth = false;
	};

	/**
	 * RAII helper that discovers and synchronizes a separate CopyPoseFromMesh companion Face
	 * USkeletalMeshComponent (standard split MetaHuman Face_AnimBP) in lockstep with Body stepping
	 * without double-advancing facial animation curves (evaluates Face with DeltaTime = 0.0f after Body
	 * finalizes its bone transforms). No-ops safely when Face uses LeaderPoseComponent or is already
	 * ticked as Body/AnimDriver/Intermediate/Garment.
	 */
	class ADO_API FScopedCompanionFaceSync
	{
	public:
		FScopedCompanionFaceSync() = default;
		explicit FScopedCompanionFaceSync(
			USkinnedMeshComponent* BodyComp,
			const USkeletalMeshComponent* AnimDriver = nullptr,
			const TArray<USkeletalMeshComponent*>* OptionalIntermediates = nullptr,
			const USkinnedMeshComponent* OptionalExcludeComp = nullptr);
		~FScopedCompanionFaceSync() = default;

		FScopedCompanionFaceSync(const FScopedCompanionFaceSync&) = delete;
		FScopedCompanionFaceSync& operator=(const FScopedCompanionFaceSync&) = delete;
		FScopedCompanionFaceSync(FScopedCompanionFaceSync&& Other) noexcept
			: WeakFaceSkel(MoveTemp(Other.WeakFaceSkel))
			, FaceGuard(MoveTemp(Other.FaceGuard))
			, bShouldSync(Other.bShouldSync)
		{
			Other.WeakFaceSkel.Reset();
			Other.bShouldSync = false;
		}
		FScopedCompanionFaceSync& operator=(FScopedCompanionFaceSync&& Other) noexcept
		{
			if (this != &Other)
			{
				Restore();
				WeakFaceSkel = MoveTemp(Other.WeakFaceSkel);
				FaceGuard = MoveTemp(Other.FaceGuard);
				bShouldSync = Other.bShouldSync;
				Other.WeakFaceSkel.Reset();
				Other.bShouldSync = false;
			}
			return *this;
		}

		void Attach(
			USkinnedMeshComponent* BodyComp,
			const USkeletalMeshComponent* AnimDriver = nullptr,
			const TArray<USkeletalMeshComponent*>* OptionalIntermediates = nullptr,
			const USkinnedMeshComponent* OptionalExcludeComp = nullptr);
		void Restore();

		bool IsActive() const { return bShouldSync && WeakFaceSkel.IsValid(); }
		USkeletalMeshComponent* GetFaceComponent() const { return WeakFaceSkel.Get(); }

		/** Evaluates CopyPoseFromMesh on Face using 0.0f delta after Body's bone transforms finalize. */
		void SyncPoseFromBody(bool bMarkRenderDirty = true);

	private:
		TWeakObjectPtr<USkeletalMeshComponent> WeakFaceSkel;
		FScopedSkeletalAuditGuard FaceGuard;
		bool bShouldSync = false;
	};

	/** Waits for shaders already asked for. Draw once first, since drawing is what asks. @return false when time ran out. */
	ADO_API bool WaitForShaders(float MaxSeconds);

	/** What happened while a lens stepped a real Play world. All zero when it did not. */
	struct FPlayStepStats
	{
		/** True when the whole running game was stepped, instead of only the body and garment. */
		bool bSteppedRealPlay = false;
		/** Whole game frames stepped. */
		int32 FrameCount = 0;
		/** Frames in which the garment was not on screen. Games may simulate off-screen cloth more cheaply. Hardware ray tracing can hide such frames from this count. */
		int32 OffCameraFrameCount = 0;
		/** Frames in which game code replaced or moved the requested clip, so the motion was not the requested one. */
		int32 MotionMismatchFrameCount = 0;
		/** True when Play stopped or paused before the lens had seen the whole motion. */
		bool bStoppedEarly = false;
		/** Anything that limits how far the result can be trusted (empty when nothing does). */
		FString Note;
	};

	/**
	 * Steps a running Play (PIE or game) world by whole frames of a fixed length, for lenses that need the garment as the
	 * game really runs it: its own tick order, cloth settings, colliders and floor. The lens sets the clip position for
	 * every frame, so each run sees the same motion. The player's view is moved to face the body and put back at the end.
	 */
	class ADO_API FScopedPlayStepper
	{
	public:
		FScopedPlayStepper() = default;
		~FScopedPlayStepper();

		FScopedPlayStepper(const FScopedPlayStepper&) = delete;
		FScopedPlayStepper& operator=(const FScopedPlayStepper&) = delete;

		/** True for a game world that has begun play and is neither paused nor in the middle of a tick. */
		static bool CanStep(const UWorld* World);

		/** @return false, leaving everything untouched, when World cannot be stepped. */
		bool Begin(UWorld* World, USkinnedMeshComponent* Body, USkinnedMeshComponent* Garment);

		/** Steps the game as it is, leaving the player's view alone. For lenses that judge what the player sees. */
		bool Begin(UWorld* World);

		/** The component and clip checked against game code taking the animation over. Both may be null (live pose). */
		void SetExpectedMotion(USkeletalMeshComponent* AnimDriver, const UAnimSequenceBase* Clip);

		bool IsActive() const { return bActive; }

		/** Runs one game frame. @return false once the world can no longer be stepped. */
		bool StepFrame(float DeltaSec);

		/** True when the garment's own cloth simulation is enabled and running, for skeletal mesh and Chaos cloth components alike. */
		bool IsGarmentSimulating() const;

		/** Makes the garment start from the current pose with no leftover motion on the next frame, without rebuilding its cloth. */
		void ResetCloth();

		const FPlayStepStats& GetStats() const { return Stats; }

	private:
		void AimCamera();

		TWeakObjectPtr<UWorld> WeakWorld;
		TWeakObjectPtr<USkinnedMeshComponent> WeakBody;
		TWeakObjectPtr<USkinnedMeshComponent> WeakGarment;
		TWeakObjectPtr<USkeletalMeshComponent> WeakDriver;
		TWeakObjectPtr<const UAnimSequenceBase> WeakClip;
		TWeakObjectPtr<ACameraActor> WeakCamera;
		TWeakObjectPtr<AActor> WeakPrevViewTarget;
		FVector CameraDir = FVector::ForwardVector;
		FPlayStepStats Stats;
		bool bActive = false;
	};

	ADO_API void AddPlayStepStatsToJson(FJsonObject& Json, const FPlayStepStats& Stats);

	/**
	 * Fails a report whose motion was not the requested one: PLAY_STOPPED_EARLY when Play ended or paused partway,
	 * PLAY_MOTION_OVERRIDDEN when game code took over the animation. @return true if it did.
	 */
	ADO_API bool ApplyPlayStepVerdict(const FPlayStepStats& Stats, bool& bInOutPassed, FString& InOutFailureCode, TArray<FString>& InOutFailureCodes);

	// -------------------------------------------------------------------------
	// 2. Translucent / Sheer / Glass Depth-Proxy AOV Helpers
	// -------------------------------------------------------------------------

	/** Returns true when Prim has >= 1 material slot and every slot uses a non-null translucent blend mode. */
	ADO_API bool IsComponentPurelyTranslucentMaterial(const UPrimitiveComponent* Prim);

	/** Returns true when Prim has at least one material slot using a translucent blend mode. */
	ADO_API bool DoesComponentUseAnyTranslucentMaterial(const UPrimitiveComponent* Prim);

	/**
	 * Software-rasterizes TranslucentGeoms into InOutComposite for background (or closer) depth pixels so
	 * translucent/sheer/glass components invisible to UE 5.9 SCS_SceneDepth still populate DepthPixels and
	 * geometric NormalPixels. Supports both orthographic (OrthoWidth) and perspective (FOV degrees) cameras.
	 * When bPreserveExistingHdr is true, live GPU HdrColorPixels are left intact so Lumen/Lookdev HDR checks
	 * measure real GPU shading on translucent pixels.
	 * CloserDepthBiasCm controls overwriting already-populated opaque GPU depth pixels:
	 *   - < 0.0f: fill background pixels ONLY (never overwrite opaque GPU normal-mapped pixels, e.g. MetaHuman Face seams).
	 *   - 0.0f: overwrite when SwD < GpuD (use for purely translucent components).
	 *   - > 0.0f (e.g. 0.25f): overwrite only when SwD + CloserDepthBiasCm < GpuD (protects opaque pixels on mixed meshes from GPU-vs-CPU raster depth jitter).
	 */
	ADO_API bool MergeSoftwareTranslucentIntoAovFrame(
		FAovFrame& InOutComposite,
		const TArray<const FActualGpuMeshReadbackData*>& TranslucentGeoms,
		const FVector& CamLoc,
		const FRotator& CamRot,
		bool bOrthographic,
		float OrthoWidthOrFov,
		int32 Res,
		float MaxValidDepth,
		bool bPreserveExistingHdr = true,
		TBitArray<>* OutFilledTranslucentMask = nullptr,
		float CloserDepthBiasCm = 0.0f);

	// -------------------------------------------------------------------------
	// 3. Intrinsic Skeleton & Actor Coordinate Frames (Facing/Pose-Invariant)
	// -------------------------------------------------------------------------

	struct FIntrinsicCharacterFrame
	{
		FVector Origin = FVector::ZeroVector;
		FVector UpAxis = FVector::UpVector;
		FVector LeftAxis = FVector::ForwardVector; // Character anatomical left (+X on MetaHuman)
		FVector FwdAxis = FVector::RightVector;    // Character facing forward (+Y on MetaHuman)
		bool bDerivedFromSkeleton = false;
		bool bPolarityVerified = false;
	};

	/**
	 * Derives a pose- and rig-invariant orthonormal character frame (UpAxis, LeftAxis, FwdAxis) from
	 * cross-DCC skeleton landmarks (Pelvis->Neck/SpineTop, Clavicles/UpperArms in true 3D without Z-flattening)
	 * and verifies forward polarity via Eye-vs-Head and Toe/Ball-vs-Foot landmarks so mirrored, Mixamo (-Y),
	 * Blender (+X), and reclined/prone characters orient accurately.
	 */
	ADO_API FIntrinsicCharacterFrame DeriveIntrinsicCharacterFrame(
		const USkinnedMeshComponent* SkinnedComp,
		bool bAllowRefPoseFallback = true);

	/**
	 * Derives a Lookdev framing basis for an AActor: delegates to DeriveIntrinsicCharacterFrame when the actor
	 * (or attached child actors) contains a humanoid USkinnedMeshComponent, otherwise aligns Fwd/Up to the
	 * actor's own world orientation (identity actor -> Fwd=+Y, Up=+Z for exact backward compatibility).
	 */
	ADO_API FIntrinsicCharacterFrame DeriveActorLookdevFrame(const AActor* TargetActor);

	/**
	 * Skeleton-landmark-anchored anatomical bust / chest ROI & bilateral breast-apex descriptors in Frame coordinates
	 * (relative to Frame.Origin along Frame.UpAxis / Frame.LeftAxis / Frame.FwdAxis).
	 * Immune to headless modular MetaHuman Body meshes lacking a companion Face component (never shifts 15 cm into
	 * hips/fingertips when head geometry is absent!).
	 */
	struct FAnatomicalBustRegion
	{
		bool bValid = false;
		bool bDerivedFromSkeleton = false;
		double PelvisUp = 0.0;
		double ClavicleUp = 0.0;
		double TorsoSpanCm = 0.0;
		double TorsoHalfWidthCm = 14.0;
		double UnderbustUp = 0.0;
		double BustBandMinUp = 0.0;
		double BustBandMaxUp = 0.0;
		double CollarUp = 0.0;
		double BustApexUp = 0.0;
		double BustApexLatHalfSepCm = 8.0;
		double BustApexCapRadiusCm = 3.2;
		bool bHasBilateralApex = false;
		double LeftApexUp = 0.0;
		double LeftApexLat = 0.0;
		double LeftApexFwd = 0.0;
		double RightApexUp = 0.0;
		double RightApexLat = 0.0;
		double RightApexFwd = 0.0;
		double BodySternumFwd = 0.0;
		float BodyBustProminenceMm = 0.0f;
	};

	ADO_API bool ResolveAnatomicalBustRegion(
		const USkinnedMeshComponent* BodySkinned,
		const FActualGpuMeshReadbackData& BodyGeom,
		const FActualGpuMeshReadbackData* OptionalFaceGeom,
		const FIntrinsicCharacterFrame& Frame,
		FAnatomicalBustRegion& OutRegion);

	// -------------------------------------------------------------------------
	// 4. Welded Spatial, Normal-Gated & 1D Solid-Winding Geometry Primitives
	// -------------------------------------------------------------------------

	ADO_API FVector ClosestPointOnTriangle3D(
		const FVector& P,
		const FVector& A,
		const FVector& B,
		const FVector& C);

	/**
	 * 27-neighbor distance-verified spatial-hash vertex welding (default 0.03 cm = 0.3 mm UV-seam tolerance).
	 * Never uses single-cell quantization that splits UV-seam copies across cell boundaries.
	 */
	ADO_API void BuildWeldedVertexClusters27(
		const TArray<FVector>& Positions,
		const TBitArray<>* OptionalValidMask,
		double WeldTolCm,
		TArray<int32>& OutVertToCanon,
		TArray<FVector>& OutCanonPositions);

	enum class ENearestNormalPolicy : uint8
	{
		/** Pure Euclidean nearest neighbor (ignores normals). */
		ClosestEuclidean,
		/** Collinear |Dot| co-located tie-breaker (preserves 180-deg folded-triangle self-matching). */
		CollinearCoLocatedTieBreak,
		/** Prefers same-hemisphere surface matches (Dot >= MinSameHemisphereDot) over opposing walls across air gaps. */
		SameHemispherePreferred,
	};

	/**
	 * Finds the surface patch with the highest median value, with no notion of body regions.
	 * Points are bucketed into cubic cells of CellCm (tested on two half-cell-offset lattices so a patch straddling a
	 * cell border is still found). Using a patch median means a localized defect is not diluted by the rest of a large
	 * garment, while a few stray vertices cannot trip a gate. Cells with fewer than MinPointsPerPatch points are ignored.
	 * Returns false when no cell holds enough points.
	 */
	ADO_API bool FindWorstPatchMedian(
		const TArray<FVector>& Points,
		const TArray<float>& Values,
		double CellCm,
		int32 MinPointsPerPatch,
		float& OutMedian,
		TArray<int32>& OutPatchMembers);

	class ADO_API FNormalGatedPointCloud
	{
	public:
		TArray<FVector> Points;
		TArray<FVector> Normals;
		TMap<FInt64Vector, TArray<int32>> Cells;
		FVector Origin = FVector::ZeroVector;
		double CellSizeCm = 2.0;

		void Build(const TArray<FVector>& InPoints, const TArray<FVector>& InNormals, double InCellSizeCm);
		FInt64Vector ToCell(const FVector& P) const;

		int32 QueryNearestIndex(
			const FVector& Q,
			double& OutDistCm,
			int32 MaxRadius = 4,
			const FVector* OptionalTargetNormal = nullptr,
			ENearestNormalPolicy Policy = ENearestNormalPolicy::CollinearCoLocatedTieBreak,
			double MinSameHemisphereDot = -0.25) const;
	};

	/**
	 * 1D signed solid-winding ray confirmation for distinguishing true interior penetration into a closed
	 * volume from sitting outside behind a thin shell or opposing crevice wall (e.g., ear pinna / cleavage / axilla).
	 * Traces QueryPt + s * UnitRayDir for s in (0, MaxRayDistCm] across CandidateTriIndices, clusters coincident
	 * seam crossings within 0.01 cm, cancels 0.3 mm UV-seam silhouette fans, and returns true iff the ray's
	 * maximum forward exit-minus-enter prefix sum is >= 1.
	 */
	ADO_API bool ConfirmInteriorPointBySignedRayWinding(
		const FVector& QueryPt,
		const FVector& UnitRayDir,
		double MaxRayDistCm,
		TArrayView<const int32> CandidateTriIndices,
		const TFunctionRef<bool(int32 TriIdx, FVector& OutP0, FVector& OutP1, FVector& OutP2, FVector& OutUnitNormal)>& GetTriangleFn);

	/** Limits for FSurfaceTriangleGrid::IsSkinThroughCloth. Every lens uses these defaults, so two lenses never disagree about one point. */
	struct FSkinThroughClothLimits
	{
		/** Skin less than this far outside the cloth is grazing contact, not a fault. 1 mm, as in AuditGarmentFit. */
		double MinDepthCm = 0.10;
		/** Cloth deeper under the skin than this belongs to another part of the body or another layer. */
		double MaxDepthCm = 1.80;
		/** Cloth up to this far outside the skin still covers it. */
		double CoverReachCm = 6.0;
		/** Only cloth facing roughly the same way as the skin counts. */
		double MinFacingDot = 0.50;
	};

	/**
	 * Triangles of one drawn mesh in a uniform grid, for asking about the surface near a point.
	 * IsSkinThroughCloth is the one shared answer to "does skin show through the cloth here?". A lens chooses which
	 * skin points to ask about (its body region, its distance from hems and cuffs) and how many it tolerates.
	 */
	class ADO_API FSurfaceTriangleGrid
	{
	public:
		struct FTri { FVector P0, P1, P2, OutN; bool bNearHemOrFloor = false; };
		TArray<FTri> Tris;
		TMap<FIntVector, TArray<int32, TInlineAllocator<8>>> Cells;
		FVector Origin = FVector::ZeroVector;
		double CellSizeCm = 3.5;

		/** Triangles touching HemNeighborVerts, or lying wholly at or below FloorPoolMaxZ, are marked bNearHemOrFloor. */
		void Build(
			const FActualGpuMeshReadbackData& Mesh,
			const FVector& InOrigin,
			double InCellCm = 3.5,
			const TBitArray<>* HemNeighborVerts = nullptr,
			double FloorPoolMaxZ = -DBL_MAX);

		/**
		 * True when cloth facing the same way as the skin lies just under it and no cloth covers it from outside.
		 * With bIgnoreHemOrFloorTris (bare feet), cloth marked bNearHemOrFloor cannot be the cloth under the skin.
		 */
		bool IsSkinThroughCloth(
			const FVector& SkinPt,
			const FVector& UnitSkinNormal,
			float& OutDepthMm,
			bool bIgnoreHemOrFloorTris = false,
			const FSkinThroughClothLimits& Limits = FSkinThroughClothLimits()) const;
	};

	/** One cloth triangle with its centre and drawn-side normal. */
	struct FClothFoldTri { FVector P0, P1, P2, Cent, Norm; };

	/**
	 * Counts Candidates (cloth folded back on itself) that are not simply the inner lining of an outer cloth layer in Outward.
	 * OutMeanLocation, when given, receives the mean centre of the counted triangles.
	 */
	ADO_API int32 CountClothFoldsNotLining(
		const TArray<FClothFoldTri>& Candidates,
		const TArray<FClothFoldTri>& Outward,
		const FVector& Origin,
		FVector* OutMeanLocation = nullptr);

	/** Where to look for a pouch: a height band on the front of the body, in the character's own directions (unit vectors). */
	struct FClothPouchBand
	{
		FVector Origin = FVector::ZeroVector;
		FVector Up = FVector::ZAxisVector;
		FVector Left = FVector::XAxisVector;
		FVector Fwd = FVector::YAxisVector;
		/** Heights above Origin along Up. */
		double TopUpCm = 0.0;
		double BottomUpCm = 0.0;
		/** Cloth and skin further than this to either side of Origin are ignored. */
		double MaxAbsLeftCm = 12.0;
	};

	struct FClothPouchReading
	{
		/** False when the band is under 8 cm tall, holds too little cloth, the garment is open at the front, or a hip is bent past 90 degrees. */
		bool bMeasured = false;
		bool bOpenFront = false;
		/** How far cloth stands out past a straight line between the cloth above and below it, less the same bulge in the body. */
		float BulgeMm = 0.0f;
		/** Steepest inward drop just under a bulge of 6 mm or more; 0 = hangs straight down. */
		float LipDeg = 0.0f;
		/** Triangles folded back on themselves, linings excluded. */
		int32 FoldTriCount = 0;
		FVector Location = FVector::ZeroVector;
		/** Left empty by the measurement; a caller that keeps readings from several poses fills it while each pose is live. */
		FString NearestBone;
	};

	/** The one shared pass/fail rule for a pouch. A smooth bulge alone is loose cloth, not a fault. */
	struct FClothPouchLimits
	{
		/** 0 or less turns the whole check off, folds included. */
		float MaxBulgeMm = 16.0f;
		float MaxLipDeg = 38.0f;
		int32 MinFoldTrisWithBulge = 3;
		int32 MinFoldTrisAlone = 5;

		bool IsBuckled(const FClothPouchReading& R) const
		{
			if (!R.bMeasured || MaxBulgeMm <= 0.0f) return false;
			const bool bSharp = (MaxLipDeg <= 0.0f) || (R.LipDeg > MaxLipDeg) || (R.FoldTriCount >= MinFoldTrisWithBulge);
			return (R.BulgeMm > MaxBulgeMm && bSharp) || (R.FoldTriCount >= MinFoldTrisAlone);
		}
	};

	/**
	 * The one shared measurement of cloth buckled into a pouch on the front of the body. Garment fit, drape and the walking
	 * lens all call it, so they agree about the same frame. Cloth and Body must be in the same space as Band; vertices
	 * masked out by ValidSectionVertexMask are ignored.
	 */
	ADO_API FClothPouchReading MeasureClothPouch(
		const FActualGpuMeshReadbackData& Cloth,
		const FActualGpuMeshReadbackData& Body,
		const FClothPouchBand& Band);

	/** Marks render vertices that move mostly with the upper arm, forearm or hand. All false when skin weights can't be read. */
	ADO_API void BuildArmVertexMask(
		const USkinnedMeshComponent* SkinnedComp,
		int32 LodIdx,
		int32 NumVerts,
		TBitArray<>& OutIsArmVert);

	/** Copies In with arm and hand vertices masked out. Returns false, leaving Out alone, when there are none to mask. */
	ADO_API bool CopyWithoutArms(
		const FActualGpuMeshReadbackData& In,
		const USkinnedMeshComponent* Comp,
		FActualGpuMeshReadbackData& Out);

	/**
	 * The one shared place to look for a waist pouch: the front of the body from just above the hips to just below the bust,
	 * sized by the pelvis-to-neck distance, so it follows the body in any pose. All points and hints in one space.
	 * Returns false, leaving Out alone, when the points are too close together.
	 */
	ADO_API bool MakeFrontWaistBand(
		const FVector& Pelvis,
		const FVector& Neck,
		const FVector& LeftHint,
		const FVector& FwdHint,
		FClothPouchBand& Out);

	/**
	 * MeasureClothPouch at the front of the waist, for world-space geometry: takes the band from the body's bones, and
	 * ignores arms, hands and sleeves. FallbackBand is used only when the body has no pelvis and neck bones.
	 * Not measured (bMeasured false) with a hip bent past 90 degrees: the lap then stands further out than the belly.
	 */
	ADO_API FClothPouchReading MeasureFrontWaistPouch(
		const FActualGpuMeshReadbackData& Cloth,
		const USkinnedMeshComponent* ClothComp,
		const FActualGpuMeshReadbackData& Body,
		const USkinnedMeshComponent* BodyComp,
		const FClothPouchBand& FallbackBand);

	// -------------------------------------------------------------------------
	// 5. Structured Offender Sorting & Machine-Readable SummaryJson Serialization
	// -------------------------------------------------------------------------

	/**
	 * Maintains a bounded buffer of highest-|SeverityMm| offenders while streaming through vertices/frames
	 * (evicting the lowest-severity entry once InOutOffenders.Num() >= MaxBuffer) so late peak-severity
	 * defects are never silently dropped by an early capacity cap before FinalizeTopOpticsOffenders runs.
	 */
	ADO_API void PushBoundedOpticsOffender(
		TArray<FOpticsVertexOffender>& InOutOffenders,
		FOpticsVertexOffender&& Candidate,
		int32 MaxBuffer = 64);

	/**
	 * Deterministically sorts InOutOffenders descending by |SeverityMm| (tie-broken by VertexIndex, FrameIndex,
	 * IssueType) and trims to MaxKeep entries so every ADO lens emits bounded, reproducible TopOffenders.
	 */
	ADO_API void FinalizeTopOpticsOffenders(
		TArray<FOpticsVertexOffender>& InOutOffenders,
		int32 MaxKeep = 16);

	struct FOpticsJsonMetric
	{
		FString Key;
		double NumberValue = 0.0;
		FString StringValue;
		bool bBoolValue = false;
		uint8 ValueKind = 0; // 0=Number, 1=String, 2=Bool

		static FOpticsJsonMetric Number(const TCHAR* InKey, double Val)
		{
			FOpticsJsonMetric M;
			M.Key = InKey;
			M.NumberValue = Val;
			M.ValueKind = 0;
			return M;
		}
		static FOpticsJsonMetric Str(const TCHAR* InKey, const FString& Val)
		{
			FOpticsJsonMetric M;
			M.Key = InKey;
			M.StringValue = Val;
			M.ValueKind = 1;
			return M;
		}
		static FOpticsJsonMetric Bool(const TCHAR* InKey, bool Val)
		{
			FOpticsJsonMetric M;
			M.Key = InKey;
			M.bBoolValue = Val;
			M.ValueKind = 2;
			return M;
		}
	};

	/**
	 * Serializes a machine-readable JSON summary (lensName, passed, failureCode, failureCodes[], scalar metrics,
	 * and topOffenders[]) with finite-float sanitization and zero public Json header dependencies (safe for
	 * zero-collision vendoring and LoadingPhase=None optional adapter modules).
	 */
	ADO_API FString BuildOpticsSummaryJson(
		const TCHAR* LensName,
		bool bPassed,
		const FString& FailureCode,
		const TArray<FString>& FailureCodes,
		TArrayView<const FOpticsJsonMetric> Metrics,
		TArrayView<const FOpticsVertexOffender> TopOffenders,
		int32 MaxOffenders = 16);
}

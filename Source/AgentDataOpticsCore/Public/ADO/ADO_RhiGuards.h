// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// UE 5.9 RHI CPU-accessibility guards, material fallback/BaseColor optics,
// persistent batched GPU RHI capture session (with deterministic -NullRHI software rasterizer),
// and full-detail VT-converged showcase screenshot capture.

#pragma once

#include "CoreMinimal.h"
#include "Components/SkinnedMeshComponent.h"
#include "UObject/StrongObjectPtr.h"
#include "ADO/ADO_Types.h"

class UWorld;
class UObject;
class UPrimitiveComponent;
class USkinnedMeshComponent;
class FPreviewScene;
class UTextureRenderTarget2D;
class USceneCaptureComponent2D;
class FMultiSizeIndexContainer;
class FStaticMeshVertexBuffer;
class FSkinWeightVertexBuffer;
struct FSkelMeshRenderSection;
class IConsoleVariable;

namespace ADO_NS
{
	ADO_API bool IsMultiSizeIndexContainerCPUAccessible(const FMultiSizeIndexContainer& Container);
	ADO_API bool IsStaticMeshTangentsCPUAccessible(const FStaticMeshVertexBuffer& SMVB, uint32 ExpectedVerts);
	ADO_API bool IsStaticMeshUVsCPUAccessible(const FStaticMeshVertexBuffer& SMVB, uint32 ExpectedVerts);
	ADO_API bool IsSkinWeightsCPUAccessible(const FSkinWeightVertexBuffer* SW, uint32 ExpectedVerts);

	ADO_API bool CheckComponentHasFallbackOrInvalidMaterial(UPrimitiveComponent* Comp, bool bVerifyRuntimeShaderMap = false);
	ADO_API bool DoesGroomComponentMaterialSlotRequireStrandsUsage(UPrimitiveComponent* GroomComp, int32 TargetSlotIndex);
	ADO_API bool ComponentUsesDitheredMaskedOpacity(UPrimitiveComponent* Comp);

	/**
	 * Collects all UPrimitiveComponent instances on RootActor and (when bIncludeAttachedChildActors is true)
	 * recursively across all non-hidden attached child actors via AActor::GetAttachedActors.
	 */
	ADO_API void CollectActorHierarchyPrimitiveComponents(
		AActor* RootActor,
		TArray<UPrimitiveComponent*>& OutPrimitives,
		bool bIncludeAttachedChildActors = true);

	/**
	 * Returns true if Comp is a UChaosClothComponent (or subclass) via zero-link reflection.
	 * Returns false when ADO_WITH_CHAOS_CLOTH == 0.
	 */
	ADO_API bool IsChaosClothComponent(const UPrimitiveComponent* Comp);

	/**
	 * Spawns a transient UChaosClothComponent (if ChaosClothAsset plugin is enabled) or generic
	 * USkinnedMeshComponent inside Scene for a non-USkeletalMesh USkinnedAsset (e.g. UChaosClothAssetBase)
	 * via UE reflection — zero link dependency on ChaosClothAssetEngine!
	 */
	ADO_API USkinnedMeshComponent* SpawnTransientChaosClothComponent(UObject* SkinnedClothAsset, FPreviewScene& Scene);

	/**
	 * Accumulates active MorphTarget local-space pre-skin position deltas (and optional TangentZ normal deltas)
	 * for LodIndex into OutPreSkinDeltas. Returns true if at least one non-zero morph delta was accumulated.
	 */
	ADO_API bool AccumulateActiveMorphTargetPositionDeltas(
		const USkinnedMeshComponent* SkinnedComp,
		int32 LodIndex,
		int32 NumVerts,
		TArray<FVector3f>& OutPreSkinDeltas,
		TArray<FVector3f>* OutOptionalPreSkinTangentZDeltas = nullptr);

	/**
	 * Skins a pre-skin local-space morph delta vector using the vertex's Section BoneMap and RefToLocals.
	 */
	ADO_API FVector3f ComputeSkinnedMorphPositionDelta(
		uint32 VertexIndex,
		const FVector3f& PreSkinDelta,
		const FSkelMeshRenderSection& Section,
		const FSkinWeightVertexBuffer& SkinWeightBuffer,
		const TArray<FMatrix44f>& RefToLocals);

	ADO_API FBaseColorStats EvaluateBaseColorAndHdrOptics(
		const TArray<FLinearColor>& BaseColorPixels,
		const TArray<FLinearColor>& HdrPixels,
		const TArray<bool>& PixelIsForeground,
		int32 ResW,
		int32 ResH,
		UPrimitiveComponent* OptionalComp = nullptr);

	ADO_API bool ReadActualGpuSkinCacheGeometryForComponent(
		USkinnedMeshComponent* Comp,
		FActualGpuMeshReadbackData& OutData);

	ADO_API bool ExtractActualWorldGeometryForPrimitive(
		UPrimitiveComponent* PrimComp,
		FActualGpuMeshReadbackData& OutData);

	/**
	 * Resolves a bone's world-space transform safely without UE 5.9's silent FMatrix::Identity (0,0,0) fallback
	 * on unregistered components, empty ComponentSpaceTransforms, or missing LeaderPoseComponent bones.
	 * When bAllowRefPoseFallback is true and live ComponentSpaceTransforms is empty (e.g. un-ticked -NullRHI),
	 * evaluates the bone from the RefSkeleton bind pose multiplied by ComponentTransform.
	 */
	ADO_API bool TryGetValidBoneWorldTransform(
		const USkinnedMeshComponent* SkinnedComp,
		int32 BoneIndex,
		FTransform& OutWorldTransform,
		bool bAllowRefPoseFallback = false);

	/** Name of the bone whose origin is nearest to WorldPos, or an empty string. Use it to say where something is, never as a gate input. */
	ADO_API FString FindNearestBoneName(const USkinnedMeshComponent* SkinnedComp, const FVector& WorldPos);

	ADO_API bool TryGetValidBoneWorldLocation(
		const USkinnedMeshComponent* SkinnedComp,
		FName BoneName,
		FVector& OutWorldLocation,
		bool bAllowRefPoseFallback = true);

	/**
	 * Cross-DCC humanoid skeleton landmarks resolved across UE5 Mannequin/MetaHuman, Mixamo (mixamorig:*),
	 * Unity Humanoid, Blender Rigify (.L/.R), and 3dsMax Biped naming conventions.
	 */
	struct FHumanoidSkeletonLandmarks
	{
		bool bHasPelvis = false;
		FVector PelvisLoc = FVector::ZeroVector;
		bool bHasNeck = false;
		FVector NeckLoc = FVector::ZeroVector;
		bool bHasSpineTop = false;
		FVector SpineTopLoc = FVector::ZeroVector;
		bool bHasSpineMid = false;
		FVector SpineMidLoc = FVector::ZeroVector;
		bool bHasHead = false;
		int32 HeadBoneIndex = INDEX_NONE;
		FTransform HeadWorldTransform = FTransform::Identity;
		bool bHasClavicles = false;
		int32 ClavicleLBoneIndex = INDEX_NONE;
		int32 ClavicleRBoneIndex = INDEX_NONE;
		FVector ClavicleLLoc = FVector::ZeroVector;
		FVector ClavicleRLoc = FVector::ZeroVector;
		bool bHasUpperArms = false;
		int32 UpperArmLBoneIndex = INDEX_NONE;
		int32 UpperArmRBoneIndex = INDEX_NONE;
		FVector UpperArmLLoc = FVector::ZeroVector;
		FVector UpperArmRLoc = FVector::ZeroVector;
		/** Hip and knee joints. */
		bool bHasThighs = false;
		FVector ThighLLoc = FVector::ZeroVector;
		FVector ThighRLoc = FVector::ZeroVector;
		FVector KneeLLoc = FVector::ZeroVector;
		FVector KneeRLoc = FVector::ZeroVector;
		bool bHasEyes = false;
		FVector EyeLLoc = FVector::ZeroVector;
		FVector EyeRLoc = FVector::ZeroVector;
	};

	ADO_API void ResolveHumanoidSkeletonLandmarks(
		const USkinnedMeshComponent* SkinnedComp,
		FHumanoidSkeletonLandmarks& OutLandmarks,
		bool bAllowRefPoseFallback = true);

	ADO_API double EvaluateTiltInvariantAnnularBaselineCm(const TArray<FVector>& SamplesUVW);

	ADO_API int32 ClassifyComponentLayerRank(UPrimitiveComponent* Prim);

	ADO_API void ExpandShowOnlyComponentsForGeometryCollections(
		UWorld* World,
		const TArray<UPrimitiveComponent*>& InComps,
		TArray<UPrimitiveComponent*>& OutExpandedComps,
		bool bIncludeTransientGcActors = false);

	class ADO_API FScopedIntCVarOverrides
	{
	public:
		explicit FScopedIntCVarOverrides(bool bInFlushBeforeAndAfter = false);
		~FScopedIntCVarOverrides();

		FScopedIntCVarOverrides(const FScopedIntCVarOverrides&) = delete;
		FScopedIntCVarOverrides& operator=(const FScopedIntCVarOverrides&) = delete;

		void OverrideInt(const TCHAR* Name, int32 TempVal);
		void OverrideIntIf(const TCHAR* Name, int32 ExpectedCurrentVal, int32 TempVal);
		void OverrideIntIfLess(const TCHAR* Name, int32 MinRequiredVal);
		void OverrideIntIfNotEqual(const TCHAR* Name, int32 TempVal);
		void OverrideFloat(const TCHAR* Name, float TempVal);
		void OverrideFloatIfNotEqual(const TCHAR* Name, float TempVal);
		void RestoreAll();

	private:
		struct FSavedEntry
		{
			IConsoleVariable* Var = nullptr;
			int32 PrevVal = 0;
			float PrevFloatVal = 0.0f;
			bool bIsFloat = false;
			bool bWasConsolePriority = false;
		};

		FName ScopeTag;
		int32 ScopeTagSlot = INDEX_NONE;
		bool bUsedScopeTag = false;
		bool bFlushBeforeAndAfter = false;
		bool bFlushedBeforeOverride = false;
		TArray<FSavedEntry, TInlineAllocator<8>> Saved;
	};

	struct FCaptureShowFlagOverrides
	{
		bool bSubsurfaceScattering = true;
		bool bContactShadows = true;
		bool bSpecular = true;
		bool bEnableHairStrands = false;
		bool bWarmupVirtualTextures = false;
	};

	class ADO_API FCaptureSession
	{
	public:
		FCaptureSession(UWorld* InWorld, int32 InResolution = 512, bool bInEnableHardwareRhi = true);
		~FCaptureSession();

		FCaptureSession(const FCaptureSession&) = delete;
		FCaptureSession& operator=(const FCaptureSession&) = delete;

		bool HasHardwareRhi() const;
		int32 GetResolution() const { return Resolution; }

		/**
		 * Enables project DynamicGlobalIlluminationMethod, ReflectionMethod (e.g. Lumen GI & Reflections),
		 * full LumenSurfaceCacheResolution, and bUseRayTracingIfEnabled on this session's SceneCaptureComponent2D
		 * (UE 5.9 defaults SceneCaptureComponent2D to None/None and bUseRayTracingIfEnabled=false).
		 */
		void ConfigureLookdevLightingFromProjectSettings();

		void PrepareFrameForComponents(const TArray<UPrimitiveComponent*>& Components);
		void InvalidateComponentCache(UPrimitiveComponent* Comp = nullptr);
		const FActualGpuMeshReadbackData* GetOrReadGeometry(UPrimitiveComponent* Comp);

		bool CaptureAovFrame(
			const TArray<UPrimitiveComponent*>& ShowOnlyComps,
			const FVector& CamLoc,
			const FRotator& CamRot,
			bool bOrthographic,
			float OrthoWidthOrFov,
			bool bCaptureBaseColor,
			bool bCaptureHdrColor,
			FAovFrame& OutFrame,
			bool bEnableHairStrands = false,
			bool bDisableEnvironmentBackdrop = false);

		/**
		 * Captures a single linear SceneColorHDR pass with explicit rendering-stage ShowFlags
		 * (SubsurfaceScattering, ContactShadows, Specular) and optional Virtual Texture mip warmup
		 * for differential seam/shading A/B fingerprinting.
		 */
		bool CaptureHdrPassWithShowFlags(
			const TArray<UPrimitiveComponent*>& ShowOnlyComps,
			const FVector& CamLoc,
			const FRotator& CamRot,
			bool bOrthographic,
			float OrthoWidthOrFov,
			const FCaptureShowFlagOverrides& Flags,
			TArray<FLinearColor>& OutHdrPixels);

		/**
		 * Captures an engine BufferVisualization G-Buffer pass (e.g. "Roughness", "SubsurfaceColor", "Specular", "Opacity")
		 * in linear float32 space via SCS_FinalColorHDR with auto-exposure locked to 1.0x linear gain and bloom/vignette disabled.
		 */
		bool CaptureBufferVisualizationPass(
			const TArray<UPrimitiveComponent*>& ShowOnlyComps,
			const FVector& CamLoc,
			const FRotator& CamRot,
			bool bOrthographic,
			float OrthoWidthOrFov,
			FName BufferVisName,
			TArray<FLinearColor>& OutPixels);

		/**
		 * Runs a few lightweight SceneCapture ticks on ShowOnlyComps with Virtual Texture throttle
		 * overridden so VT mips converge before BaseColor/HDR seam inspection.
		 */
		void WarmupVirtualTextures(
			const TArray<UPrimitiveComponent*>& ShowOnlyComps,
			const FVector& CamLoc,
			const FRotator& CamRot,
			bool bOrthographic,
			float OrthoWidthOrFov,
			int32 WarmupTicks = 4,
			bool bEnableHairStrands = false);

		static void SoftwareRasterizeAovFrame(
			const TArray<const FActualGpuMeshReadbackData*>& Meshes,
			const FVector& CamLoc,
			const FRotator& CamRot,
			bool bOrthographic,
			float OrthoWidthOrFov,
			int32 Res,
			FAovFrame& OutFrame);

	private:
		void EnsureComponentSkinCacheReady(USkinnedMeshComponent* Comp);
		void MarkCameraCutIfViewChanged(
			const TArray<UPrimitiveComponent*>& ShowOnlyComps,
			const FVector& CamLoc,
			const FRotator& CamRot,
			bool bOrthographic,
			float OrthoWidthOrFov,
			uint32 ShowFlagsKey = 0u,
			float MaxViewDistanceOverride = -1.0f);

		struct FSavedSkinCacheUsage
		{
			TWeakObjectPtr<USkinnedMeshComponent> Comp;
			TArray<ESkinCacheUsage> PrevUsage;
		};

		UWorld* World = nullptr;
		int32 Resolution = 512;
		bool bHardwareRhi = false;
		FScopedIntCVarOverrides ScopedCVars;
		TArray<FSavedSkinCacheUsage> SavedSkinCacheUsages;
		TStrongObjectPtr<UTextureRenderTarget2D> FloatRT;
		TStrongObjectPtr<USceneCaptureComponent2D> CaptureComp;
		TMap<TWeakObjectPtr<UPrimitiveComponent>, TUniquePtr<FActualGpuMeshReadbackData>> CachedGeometry;
		TSet<TWeakObjectPtr<UPrimitiveComponent>> PendingGpuSkinDispatchComps;
		TSet<TWeakObjectPtr<UPrimitiveComponent>> DispatchedSinceInvalidateAll;
		bool bAllPendingGpuSkinDispatch = false;

		bool bHasLastCaptureView = false;
		FVector LastCamLoc = FVector::ZeroVector;
		FRotator LastCamRot = FRotator::ZeroRotator;
		bool bLastOrthographic = false;
		float LastOrthoOrFov = 0.0f;
		float LastMaxViewDistanceOverride = -1.0f;
		uint32 LastShowFlagsKey = 0u;
		TArray<TWeakObjectPtr<UPrimitiveComponent>> LastShowOnlyComps;
	};

	ADO_API void QueryTextureStreamingPoolStatsMb(
		float& OutPoolBudgetMb,
		float& OutRequiredMb,
		float& OutOverBudgetMb);

	/**
	 * Renders a lightweight offscreen non-SceneCapture primary FSceneViewFamily pass (64x64, AllowGPUParticleUpdate=true)
	 * so UE 5.9 runs EHairStrandsBookmark::ProcessGuideInterpolation (updating Guides.DeformedRootResource triangles &
	 * RBF sample weights) and FXSystem->PreInitViews(true) before Niagara HairStrands simulation or SceneCapture2D captures.
	 * Pass OptionalShowOnlyComps to restrict rendering to only the target groom + bound parent skeletal meshes.
	 */
	ADO_API bool DispatchOffscreenPrimaryViewForHairAndParticles(
		UWorld* World,
		const TArray<UPrimitiveComponent*>& OptionalShowOnlyComps,
		const FVector& CamLoc,
		const FRotator& CamRot,
		float FovDegrees = 40.0f);

	ADO_API bool CaptureFullDetailShowcaseScreenshot(
		UWorld* World,
		const FString& OutputPngPath,
		FVector CameraLocation,
		FRotator CameraRotation,
		float FovDegrees = 35.0f,
		int32 Width = 1920,
		int32 Height = 1080,
		int32 WarmupFrames = 12,
		float ExposureBias = 0.0f);
}

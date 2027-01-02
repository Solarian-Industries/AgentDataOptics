// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ Frame Performance & Frame-Drop Data Optics implementation (ZERO UHT macros).

#include "ADO/ADO_PerfOptics.h"

#if ADO_WITH_PERF_OPTICS

#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "ADO/ADO_OpticsShared.h"
#include "Animation/MeshDeformer.h"
#include "Animation/MeshDeformerInstance.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/DynamicMeshComponent.h"
#include "Components/LightComponent.h"
#include "Components/MeshComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "ContentStreaming.h"
#include "ConvexVolume.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "DynamicRHI.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkinnedAsset.h"
#include "Engine/StaticMesh.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GPUProfiler.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "Misc/App.h"
#include "Misc/CoreDelegates.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "RHI.h"
#include "RHICommandList.h"
#include "RHIGlobals.h"
#include "RHIStats.h"
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "RenderingThread.h"
#include "SceneInterface.h"
#include "SceneTypes.h"
#include "SceneViewExtension.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "ShaderPipelineCache.h"
#include "ShowFlags.h"
#include "Slate/SceneViewport.h"
#include "StaticMeshResources.h"
#include "Stats/StatsData.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UnrealType.h"
#include "UnrealClient.h"

#if WITH_EDITOR
#include "Editor.h"
#include "Editor/EditorPerformanceSettings.h"
#include "EditorViewportClient.h"
#include "LevelEditorViewport.h"
#include "MeshDescription.h"
#include "ShaderCompiler.h"
#include "Rendering/SkeletalMeshLODModel.h"
#include "Rendering/SkeletalMeshModel.h"
#endif

#include <atomic>

namespace ADO_NS
{
	namespace PerfOpticsInternal
	{
		static int32 GetCVarIntOrDefault(const TCHAR* Name, int32 DefaultVal)
		{
			if (const IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name))
			{
				return Var->GetInt();
			}
			return DefaultVal;
		}

		static float GetCVarFloatOrDefault(const TCHAR* Name, float DefaultVal)
		{
			if (const IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name))
			{
				return Var->GetFloat();
			}
			return DefaultVal;
		}

		static float ComputePercentile(TArray<float> Values, float Percentile01)
		{
			if (Values.Num() == 0)
			{
				return 0.0f;
			}
			Values.Sort();
			const float ClampedP = FMath::Clamp(Percentile01, 0.0f, 1.0f);
			const float ExactIdx = ClampedP * static_cast<float>(Values.Num() - 1);
			const int32 Lo = FMath::Clamp(FMath::FloorToInt(ExactIdx), 0, Values.Num() - 1);
			const int32 Hi = FMath::Clamp(FMath::CeilToInt(ExactIdx), 0, Values.Num() - 1);
			const float Alpha = ExactIdx - static_cast<float>(Lo);
			return FMath::Lerp(Values[Lo], Values[Hi], Alpha);
		}

		static float ComputeMean(const TArray<float>& Values)
		{
			if (Values.Num() == 0)
			{
				return 0.0f;
			}
			double Sum = 0.0;
			for (float V : Values)
			{
				Sum += static_cast<double>(V);
			}
			return static_cast<float>(Sum / static_cast<double>(Values.Num()));
		}

		static void AddUniqueFailureCode(FPerfOpticsReport& Report, const TCHAR* Code)
		{
			const FString CodeStr(Code);
			if (!Report.FailureCodes.Contains(CodeStr))
			{
				Report.FailureCodes.Add(CodeStr);
			}
		}

		static bool IsGroomComponentByClassName(const UPrimitiveComponent* Comp)
		{
			if (!Comp)
			{
				return false;
			}
			for (const UClass* Cls = Comp->GetClass(); Cls != nullptr; Cls = Cls->GetSuperClass())
			{
				if (Cls->GetFName() == FName(TEXT("GroomComponent")))
				{
					return true;
				}
			}
			return false;
		}

		static bool IsNiagaraComponentByClassName(const UPrimitiveComponent* Comp)
		{
			if (!Comp)
			{
				return false;
			}
			for (const UClass* Cls = Comp->GetClass(); Cls != nullptr; Cls = Cls->GetSuperClass())
			{
				if (Cls->GetFName() == FName(TEXT("NiagaraComponent")))
				{
					return true;
				}
			}
			return false;
		}

		static bool IsActorVisibleInMode(const AActor* Act, bool bIsPieOrGameWorld)
		{
			if (!IsValid(Act))
			{
				return false;
			}
			if (bIsPieOrGameWorld)
			{
				return !Act->IsHidden();
			}
#if WITH_EDITOR
			if (Act->IsTemporarilyHiddenInEditor())
			{
				return false;
			}
#endif
			return !Act->IsHidden();
		}

		static bool IsPrimitiveVisibleInMode(const UPrimitiveComponent* Prim, bool bIsPieOrGameWorld)
		{
			if (!IsValid(Prim) || !Prim->IsRegistered() || !Prim->IsVisible())
			{
				return false;
			}
			if (bIsPieOrGameWorld && Prim->bHiddenInGame)
			{
				return false;
			}
			return true;
		}

		static bool IsValidRenderableMeshComponent(UPrimitiveComponent* Prim)
		{
			if (const UStaticMeshComponent* SM = Cast<UStaticMeshComponent>(Prim))
			{
				return SM->GetStaticMesh() != nullptr;
			}
			if (const USkinnedMeshComponent* Sk = Cast<USkinnedMeshComponent>(Prim))
			{
				return Sk->GetSkinnedAsset() != nullptr;
			}
			if (UDynamicMeshComponent* DM = Cast<UDynamicMeshComponent>(Prim))
			{
				return DM->GetDynamicMesh() != nullptr;
			}
			return false;
		}

		static bool InvokeZeroArgBoolUFunction(UObject* Obj, const TCHAR* FuncName, bool& OutResult)
		{
			if (!IsValid(Obj))
			{
				return false;
			}
			UFunction* Func = Obj->FindFunction(FName(FuncName));
			if (!Func || Func->ParmsSize == 0)
			{
				return false;
			}
			if (FBoolProperty* RetProp = CastField<FBoolProperty>(Func->GetReturnProperty()))
			{
				TArray<uint8> Parms;
				Parms.SetNumZeroed(Func->ParmsSize);
				Obj->ProcessEvent(Func, Parms.GetData());
				OutResult = RetProp->GetPropertyValue_InContainer(Parms.GetData());
				return true;
			}
			return false;
		}

		static bool InvokeZeroArgVoidUFunction(UObject* Obj, const TCHAR* FuncName)
		{
			if (!IsValid(Obj))
			{
				return false;
			}
			UFunction* Func = Obj->FindFunction(FName(FuncName));
			if (!Func)
			{
				return false;
			}
			TArray<uint8> Parms;
			if (Func->ParmsSize > 0)
			{
				Parms.SetNumZeroed(Func->ParmsSize);
			}
			Obj->ProcessEvent(Func, Parms.Num() > 0 ? Parms.GetData() : nullptr);
			return true;
		}

		static bool InvokeOneBoolArgVoidUFunction(UObject* Obj, const TCHAR* FuncName, bool bArg)
		{
			if (!IsValid(Obj))
			{
				return false;
			}
			UFunction* Func = Obj->FindFunction(FName(FuncName));
			if (!Func || Func->ParmsSize == 0)
			{
				return false;
			}
			TArray<uint8> Parms;
			Parms.SetNumZeroed(Func->ParmsSize);
			bool bFoundParam = false;
			for (TFieldIterator<FProperty> It(Func); It; ++It)
			{
				if (It->HasAnyPropertyFlags(CPF_Parm) && !It->HasAnyPropertyFlags(CPF_ReturnParm))
				{
					if (FBoolProperty* BoolProp = CastField<FBoolProperty>(*It))
					{
						BoolProp->SetPropertyValue_InContainer(Parms.GetData(), bArg);
						bFoundParam = true;
						break;
					}
				}
			}
			if (!bFoundParam)
			{
				return false;
			}
			Obj->ProcessEvent(Func, Parms.GetData());
			return true;
		}

		static bool IsUnsuspendedClothComponentIgnoringVisibility(const UPrimitiveComponent* Prim)
		{
			if (!IsValid(Prim) || !Prim->IsRegistered())
			{
				return false;
			}
			if (IsChaosClothComponent(Prim))
			{
				bool bEnabled = true;
				if (InvokeZeroArgBoolUFunction(const_cast<UPrimitiveComponent*>(Prim), TEXT("IsSimulationEnabled"), bEnabled) && !bEnabled)
				{
					return false;
				}
				bool bSuspended = false;
				if (InvokeZeroArgBoolUFunction(const_cast<UPrimitiveComponent*>(Prim), TEXT("IsSimulationSuspended"), bSuspended) && bSuspended)
				{
					return false;
				}
				return true;
			}
			if (const USkeletalMeshComponent* Skel = Cast<USkeletalMeshComponent>(Prim))
			{
				if (!Skel->GetAllowClothActors() || Skel->IsClothBoundToLeaderComponent())
				{
					return false;
				}
				const USkeletalMesh* SkelAsset = Skel->GetSkeletalMeshAsset();
				const bool bHasClothSetup = (Skel->GetClothingSimulationInstances().Num() > 0) ||
					(SkelAsset != nullptr && SkelAsset->GetMeshClothingAssets().Num() > 0);
				if (!Skel->bDisableClothSimulation && !Skel->IsClothingSimulationSuspended() && bHasClothSetup)
				{
					return true;
				}
			}
			return false;
		}

		static bool IsActiveClothComponent(const UPrimitiveComponent* Prim, bool bIsPieOrGameWorld)
		{
			if (!IsPrimitiveVisibleInMode(Prim, bIsPieOrGameWorld))
			{
				return false;
			}
			return IsUnsuspendedClothComponentIgnoringVisibility(Prim);
		}

		static bool IsHiddenUnsuspendedSimulatingClothComponent(const AActor* Owner, const UPrimitiveComponent* Prim, bool bIsPieOrGameWorld)
		{
			if (!IsValid(Owner) || !IsValid(Prim) || !Prim->IsRegistered())
			{
				return false;
			}
			const bool bRuntimeOrCompHidden = Owner->IsHidden() || !Prim->IsVisible() || (bIsPieOrGameWorld && Prim->bHiddenInGame);
			const bool bVis = IsActorVisibleInMode(Owner, bIsPieOrGameWorld) && IsPrimitiveVisibleInMode(Prim, bIsPieOrGameWorld);
			if (bVis || !IsUnsuspendedClothComponentIgnoringVisibility(Prim))
			{
				return false;
			}
			if (!Prim->IsComponentTickEnabled())
			{
				return false;
			}
			if (const USkeletalMeshComponent* Skel = Cast<USkeletalMeshComponent>(Prim))
			{
				if (!bIsPieOrGameWorld && !bRuntimeOrCompHidden)
				{
#if WITH_EDITOR
					// An actor merely hidden temporarily in the Editor Outliner (IsTemporarilyHiddenInEditor) only
					// advances cloth in Editor when bitfield bUpdateClothInEditor is explicitly enabled.
					if (!Skel->GetUpdateClothInEditor())
					{
						return false;
					}
#else
					return false;
#endif
				}
				// UE 5.9 only advances hidden USkeletalMeshComponent pose & ParallelClothTask when
				// VisibilityBasedAnimTickOption <= AlwaysTickPose (AlwaysTickPoseAndRefreshBones or AlwaysTickPose).
				return Skel->VisibilityBasedAnimTickOption <= EVisibilityBasedAnimTickOption::AlwaysTickPose;
			}
			return bRuntimeOrCompHidden || bIsPieOrGameWorld;
		}

		static int32 GetSkinnedMeshLod0VertexCount(const USkinnedMeshComponent* Skinned)
		{
			if (!Skinned)
			{
				return 0;
			}
			const USkinnedAsset* SkinnedAsset = Skinned->GetSkinnedAsset();
			const FSkeletalMeshRenderData* RD = Skinned->GetSkeletalMeshRenderData();
			if (!RD && SkinnedAsset)
			{
				RD = SkinnedAsset->GetResourceForRendering();
			}
			int32 ActiveLod = 0;
			if (RD && RD->LODRenderData.Num() > 0)
			{
				ActiveLod = FMath::Clamp(Skinned->GetPredictedLODLevel(), 0, FMath::Max(RD->LODRenderData.Num() - 1, 0));
				if (RD->LODRenderData.IsValidIndex(ActiveLod))
				{
					const int32 NumVerts = static_cast<int32>(RD->LODRenderData[ActiveLod].StaticVertexBuffers.PositionVertexBuffer.GetNumVertices());
					if (NumVerts > 0)
					{
						return NumVerts;
					}
				}
			}
#if WITH_EDITOR
			if (const USkeletalMesh* SkelMesh = Cast<USkeletalMesh>(SkinnedAsset))
			{
				if (const FSkeletalMeshModel* Imp = SkelMesh->GetImportedModel(); Imp && Imp->LODModels.IsValidIndex(ActiveLod))
				{
					if (Imp->LODModels[ActiveLod].NumVertices > 0)
					{
						return static_cast<int32>(Imp->LODModels[ActiveLod].NumVertices);
					}
				}
				if (SkelMesh->IsValidLODIndex(ActiveLod) && SkelMesh->HasMeshDescription(ActiveLod))
				{
					if (const FMeshDescription* MD = SkelMesh->GetMeshDescription(ActiveLod))
					{
						return MD->Vertices().Num();
					}
				}
			}
#endif
			return 0;
		}

		static bool HasValidActiveMeshDeformer(const USkinnedMeshComponent* Skinned, bool bIsPieOrGameWorld)
		{
			if (!IsPrimitiveVisibleInMode(Skinned, bIsPieOrGameWorld))
			{
				return false;
			}
			const int32 ActiveLod = FMath::Max(0, Skinned->GetPredictedLODLevel());
			return (Skinned->GetMeshDeformerInstanceForLOD(ActiveLod) != nullptr) || Skinned->HasMeshDeformer(ActiveLod);
		}

		struct FResolvedCameraAndViewport
		{
			FString ExecutionMode = TEXT("HeadlessOffscreen");
			FVector CamLoc = FVector(-400.0, 0.0, 160.0);
			FRotator CamRot = FRotator(-10.0, 0.0, 0.0);
			float FovDeg = 60.0f;
			FIntPoint ViewportResolution = FIntPoint(1280, 720);
			TWeakObjectPtr<UGameViewportClient> WeakGameViewport;
#if WITH_EDITOR
			FLevelEditorViewportClient* EditorViewportClient = nullptr;
#endif
			bool bIsPieWorld = false;
			/** Component ticked by hand each frame when the world is not playing (component A/B lens only). */
			TWeakObjectPtr<UPrimitiveComponent> WeakStepTarget;
			/** False while the target is out of view and its own settings say it would not tick there. */
			bool bStepTargetNow = false;
			/** Step for the next PIE frame: what the previous timed frame took, as in real play. ProfileGPU frames reuse the last one. */
			mutable float NextStepSeconds = 1.0f / 60.0f;

			/** @param bAllowEmpty Also return a viewport with no size, such as that of a minimized window. */
			FViewport* ResolveLiveViewport(bool bAllowEmpty = false) const
			{
				if (UGameViewportClient* GVC = WeakGameViewport.Get())
				{
					if (GVC->Viewport && (bAllowEmpty || (GVC->Viewport->GetSizeXY().X > 0 && GVC->Viewport->GetSizeXY().Y > 0)))
					{
						return GVC->Viewport;
					}
				}
#if WITH_EDITOR
				if (EditorViewportClient != nullptr && GEditor != nullptr)
				{
					if (GEditor->GetLevelViewportClients().Contains(EditorViewportClient) &&
						EditorViewportClient->Viewport &&
						(bAllowEmpty || (EditorViewportClient->Viewport->GetSizeXY().X > 0 && EditorViewportClient->Viewport->GetSizeXY().Y > 0)))
					{
						return EditorViewportClient->Viewport;
					}
				}
#endif
				return nullptr;
			}
		};

		static FBox ComputeWorldVisibleMeshBounds(UWorld* World, bool bIsPieOrGameWorld)
		{
			FBox Bounds(ForceInit);
			if (!World)
			{
				return Bounds;
			}
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				AActor* Act = *It;
				if (!IsActorVisibleInMode(Act, bIsPieOrGameWorld))
				{
					continue;
				}
				TInlineComponentArray<UPrimitiveComponent*> Prims(Act);
				for (UPrimitiveComponent* Prim : Prims)
				{
					if (!IsPrimitiveVisibleInMode(Prim, bIsPieOrGameWorld) || !IsValidRenderableMeshComponent(Prim))
					{
						continue;
					}
					const FBox CompBox = Prim->Bounds.GetBox();
					if (CompBox.IsValid && CompBox.GetExtent().GetMax() > 1.0 && CompBox.GetExtent().GetMax() < 25000.0)
					{
						Bounds += CompBox;
					}
				}
			}
			return Bounds;
		}

		static FResolvedCameraAndViewport ResolveExecutionContext(UWorld* World, const FPerfOpticsConfig& Config, bool bHardwareRhi)
		{
			FResolvedCameraAndViewport Out;
			Out.FovDeg = FMath::Clamp(Config.CameraFovDeg, 15.0f, 120.0f);
			Out.bIsPieWorld = (World != nullptr) && (World->IsPlayInEditor() || World->IsGameWorld());

			bool bGotCamera = false;
			if (!bHardwareRhi)
			{
				Out.ExecutionMode = TEXT("NullRHI");
			}
			else if (Out.bIsPieWorld)
			{
				UGameViewportClient* GVC = World->GetGameViewport();
				FViewport* GameVP = GVC ? GVC->Viewport : nullptr;
				if (GameVP && GameVP->GetSizeXY().X > 0 && GameVP->GetSizeXY().Y > 0)
				{
					Out.ExecutionMode = TEXT("PIE");
					Out.WeakGameViewport = GVC;
					Out.ViewportResolution = GameVP->GetSizeXY();
				}
				else
				{
					Out.ExecutionMode = TEXT("HeadlessOffscreen");
				}

				// In live PIE, the player camera drives GameViewport rendering; prefer the live player viewpoint
				// over explicit camera overrides unless PIE has no active viewport (headless offscreen).
				if (Out.WeakGameViewport.IsValid())
				{
					if (APlayerController* PC = World->GetFirstPlayerController())
					{
						FVector PlayerLoc = FVector::ZeroVector;
						FRotator PlayerRot = FRotator::ZeroRotator;
						PC->GetPlayerViewPoint(PlayerLoc, PlayerRot);
						Out.CamLoc = PlayerLoc;
						Out.CamRot = PlayerRot;
						if (PC->PlayerCameraManager && PC->PlayerCameraManager->GetFOVAngle() > 5.0f)
						{
							Out.FovDeg = FMath::Clamp(PC->PlayerCameraManager->GetFOVAngle(), 15.0f, 120.0f);
						}
						bGotCamera = true;
					}
				}
			}
			else
			{
#if WITH_EDITOR
				if (GEditor && !IsRunningCommandlet())
				{
					FLevelEditorViewportClient* BestClient = nullptr;
					for (FLevelEditorViewportClient* Client : GEditor->GetLevelViewportClients())
					{
						if (!Client || Client->GetWorld() != World)
						{
							continue;
						}
						if (Client->IsPerspective() && Client->Viewport &&
							Client->Viewport->GetSizeXY().X > 0 && Client->Viewport->GetSizeXY().Y > 0)
						{
							BestClient = Client;
							if (Client == GCurrentLevelEditingViewportClient)
							{
								break;
							}
						}
					}
					if (BestClient && BestClient->Viewport)
					{
						Out.ExecutionMode = TEXT("EditorViewport");
						Out.EditorViewportClient = BestClient;
						Out.ViewportResolution = BestClient->Viewport->GetSizeXY();
						if (!Config.bHasExplicitCamera)
						{
							Out.CamLoc = BestClient->GetViewLocation();
							Out.CamRot = BestClient->GetViewRotation();
							if (BestClient->ViewFOV > 5.0f)
							{
								Out.FovDeg = FMath::Clamp(BestClient->ViewFOV, 15.0f, 120.0f);
							}
							bGotCamera = true;
						}
					}
				}
#endif
				if (Out.ResolveLiveViewport() == nullptr)
				{
					Out.ExecutionMode = TEXT("HeadlessOffscreen");
				}
			}

			if (!bGotCamera && Config.bHasExplicitCamera)
			{
				Out.CamLoc = Config.CameraLocation;
				Out.CamRot = Config.CameraRotation;
				bGotCamera = true;
			}

			if (!bGotCamera)
			{
				const FBox SceneBounds = ComputeWorldVisibleMeshBounds(World, Out.bIsPieWorld);
				if (SceneBounds.IsValid)
				{
					const FVector Center = SceneBounds.GetCenter();
					const double Radius = FMath::Clamp(SceneBounds.GetExtent().Size(), 50.0, 4000.0);
					const double HalfFovRad = FMath::DegreesToRadians(FMath::Clamp(Out.FovDeg * 0.5, 10.0, 60.0));
					const double Dist = FMath::Max(Radius / FMath::Tan(HalfFovRad) * 1.25, 180.0);
					Out.CamLoc = Center + FVector(-Dist * 0.92, -Dist * 0.25, Dist * 0.28);
					Out.CamRot = (Center - Out.CamLoc).Rotation();
				}
			}

			if (Out.ViewportResolution.X <= 0 || Out.ViewportResolution.Y <= 0)
			{
				Out.ViewportResolution = FIntPoint(1280, 720);
			}
			return Out;
		}

		static FConvexVolume BuildCameraFrustum(const FVector& CamLoc, const FRotator& CamRot, float FovDeg, float AspectRatio)
		{
			const FMatrix ViewRotationMatrix = FInverseRotationMatrix(CamRot) * FMatrix(
				FPlane(0, 0, 1, 0),
				FPlane(1, 0, 0, 0),
				FPlane(0, 1, 0, 0),
				FPlane(0, 0, 0, 1));
			const FMatrix ViewMatrix = FTranslationMatrix(-CamLoc) * ViewRotationMatrix;
			const float HalfFovRad = FMath::DegreesToRadians(FMath::Clamp(FovDeg * 0.5f, 5.0f, 85.0f));
			const float SafeAspect = FMath::Clamp(AspectRatio, 0.25f, 8.0f);
			// UE reverse-Z perspective projection matrix (near plane GNearClippingPlane, infinite far plane).
			// Matches UE 5.9 SceneView.cpp:819: bUseNearPlane=false because GetFrustumFarPlane extracts the reverse-Z near plane.
			const FMatrix ProjMatrix = FReversedZPerspectiveMatrix(HalfFovRad, SafeAspect, 1.0f, GNearClippingPlane);
			FConvexVolume Frustum;
			GetViewFrustumBounds(Frustum, ViewMatrix * ProjMatrix, /*bUseNearPlane=*/false);
			// The extracted planes did not reject boxes close behind the camera when measured live (the side planes meet there), so
			// add the camera plane explicitly. Plane normals point out of the volume.
			Frustum.Planes.Add(FPlane(CamLoc, -CamRot.Vector()));
			Frustum.Init();
			return Frustum;
		}

		static bool IsBoundsInsideFrustum(const FConvexVolume& Frustum, const FBoxSphereBounds& Bounds)
		{
			return Frustum.IntersectBox(Bounds.Origin, Bounds.BoxExtent);
		}

		struct FSceneActiveInventory
		{
			int32 TotalVisibleMeshComponents = 0;
			int32 ActiveMeshDeformerCount = 0;
			int32 ActiveMeshDeformerVertices = 0;
			int32 OffscreenActiveDeformerCount = 0;
			int32 OffscreenActiveDeformerVertices = 0;
			int32 OffscreenActiveClothCount = 0;
			int32 OffscreenActiveGroomCount = 0;
			int32 OffscreenActiveVfxCount = 0;
			int32 OffscreenActiveShadowLightCount = 0;
			TArray<FString> OffscreenActiveActorNames;

			int32 HiddenSimulatingClothCount = 0;
			TArray<FString> HiddenSimulatingActorNames;
			TArray<TWeakObjectPtr<UPrimitiveComponent>> HiddenSimulatingClothComponents;

			int32 ActiveTickingComponentCount = 0;
			FString TopTickingActorSummary;

			struct FCandidateHeavyActor
			{
				TWeakObjectPtr<AActor> Actor;
				FString DisplayName;
				int64 Score = 0;
				int32 ComponentCount = 0;
			};
			TArray<FCandidateHeavyActor> HeavyActorCandidates;

			TArray<TWeakObjectPtr<UPrimitiveComponent>> OutOfFrustumPrimitives;
			TArray<TWeakObjectPtr<ULightComponent>> OutOfFrustumShadowLights;
			TArray<TWeakObjectPtr<USkinnedMeshComponent>> MeshDeformerComponents;
			TArray<TWeakObjectPtr<UPrimitiveComponent>> ClothComponents;
			TArray<TWeakObjectPtr<UPrimitiveComponent>> GroomComponents;
			TArray<TWeakObjectPtr<UPrimitiveComponent>> NiagaraComponents;
			TArray<TWeakObjectPtr<ULightComponent>> DynamicShadowLightComponents;
		};

		static FSceneActiveInventory CollectSceneActiveInventory(UWorld* World, const FConvexVolume& CameraFrustum, bool bIsPieOrGameWorld)
		{
			FSceneActiveInventory Inv;
			if (!World)
			{
				return Inv;
			}

			TSet<FString> SeenOffscreenActors;
			TSet<FString> SeenHiddenSimActors;
			auto ResolveActorDisplayName = [](const AActor* Act) -> FString
			{
				if (!Act)
				{
					return FString();
				}
#if WITH_EDITOR
				const FString Label = Act->GetActorLabel();
				return Label.IsEmpty() ? Act->GetName() : Label;
#else
				return Act->GetName();
#endif
			};
			auto RecordOffscreenActor = [&Inv, &SeenOffscreenActors, &ResolveActorDisplayName](const AActor* Act)
			{
				if (!Act)
				{
					return;
				}
				const FString Name = ResolveActorDisplayName(Act);
				if (!SeenOffscreenActors.Contains(Name))
				{
					SeenOffscreenActors.Add(Name);
					Inv.OffscreenActiveActorNames.Add(Name);
				}
			};
			auto RecordHiddenSimActor = [&Inv, &SeenHiddenSimActors, &ResolveActorDisplayName](const AActor* Act)
			{
				if (!Act)
				{
					return;
				}
				const FString Name = ResolveActorDisplayName(Act);
				if (!SeenHiddenSimActors.Contains(Name))
				{
					SeenHiddenSimActors.Add(Name);
					Inv.HiddenSimulatingActorNames.Add(Name);
				}
			};

			struct FTickingActorRank
			{
				FString DisplayName;
				FString ClassName;
				int32 TickingComps = 0;
				int32 SimClothComps = 0;
				FString PrimaryTickGroup = TEXT("PrePhysics");
				int32 Score = 0;
			};
			TArray<FTickingActorRank> TickingActors;

			auto TickGroupToShortName = [](ETickingGroup TG) -> const TCHAR*
			{
				switch (TG)
				{
				case TG_PrePhysics: return TEXT("PrePhysics");
				case TG_DuringPhysics: return TEXT("DuringPhysics");
				case TG_PostPhysics: return TEXT("PostPhysics");
				case TG_PostUpdateWork: return TEXT("PostUpdate");
				default: return TEXT("Other");
				}
			};

			for (TActorIterator<AActor> It(World); It; ++It)
			{
				AActor* Act = *It;
				if (!IsValid(Act))
				{
					continue;
				}

				int32 ActorTickComps = Act->PrimaryActorTick.IsTickFunctionEnabled() ? 1 : 0;
				int32 ActorSimCloth = 0;
				ETickingGroup DominantTG = Act->PrimaryActorTick.TickGroup.GetValue();
				TInlineComponentArray<UActorComponent*> AllComps(Act);
				for (UActorComponent* Comp : AllComps)
				{
					if (IsValid(Comp) && Comp->IsRegistered() && Comp->PrimaryComponentTick.IsTickFunctionEnabled())
					{
						++Inv.ActiveTickingComponentCount;
						++ActorTickComps;
						DominantTG = Comp->PrimaryComponentTick.TickGroup.GetValue();
					}
				}

				// Scan ALL registered primitives (even hidden!) for unsuspended hidden cloth simulation leaks (PIE Drop #1).
				int32 HiddenActorSimCloth = 0;
				TInlineComponentArray<UPrimitiveComponent*> Prims(Act);
				for (UPrimitiveComponent* Prim : Prims)
				{
					if (IsHiddenUnsuspendedSimulatingClothComponent(Act, Prim, bIsPieOrGameWorld))
					{
						++Inv.HiddenSimulatingClothCount;
						++ActorSimCloth;
						++HiddenActorSimCloth;
						Inv.HiddenSimulatingClothComponents.AddUnique(Prim);
						RecordHiddenSimActor(Act);
					}
				}

				const bool bActorVisible = IsActorVisibleInMode(Act, bIsPieOrGameWorld);
				int64 HeavyActorScore = static_cast<int64>(HiddenActorSimCloth) * 50000ll;
				int32 HeavyActorCompCount = HiddenActorSimCloth;

				if (bActorVisible)
				{
					for (UPrimitiveComponent* Prim : Prims)
					{
						if (!IsPrimitiveVisibleInMode(Prim, bIsPieOrGameWorld))
						{
							continue;
						}

						const bool bInFrustum = IsBoundsInsideFrustum(CameraFrustum, Prim->Bounds);
						const bool bIsGroom = IsGroomComponentByClassName(Prim);
						const bool bIsNiagara = IsNiagaraComponentByClassName(Prim);
						const bool bIsCloth = IsActiveClothComponent(Prim, bIsPieOrGameWorld);
						USkinnedMeshComponent* Skinned = Cast<USkinnedMeshComponent>(Prim);
						const bool bHasDeformer = HasValidActiveMeshDeformer(Skinned, bIsPieOrGameWorld);

						if (IsValidRenderableMeshComponent(Prim) && !bIsGroom && !bIsNiagara)
						{
							++Inv.TotalVisibleMeshComponents;
						}

						if (Skinned)
						{
							const int32 SkVerts = GetSkinnedMeshLod0VertexCount(Skinned);
							if (SkVerts > 0 || bHasDeformer || bIsCloth || Skinned->GetSkinnedAsset() != nullptr)
							{
								HeavyActorScore += FMath::Max<int64>(SkVerts, 1) + (bHasDeformer ? 100000ll : 0ll) + (bIsCloth ? 50000ll : 0ll);
								++HeavyActorCompCount;
							}
						}
						else if (const UStaticMeshComponent* SMComp = Cast<UStaticMeshComponent>(Prim))
						{
							if (const UStaticMesh* SM = SMComp->GetStaticMesh())
							{
								int32 SmVerts = 0;
								if (const FStaticMeshRenderData* SMRD = SM->GetRenderData(); SMRD && SMRD->LODResources.Num() > 0)
								{
									SmVerts = SMRD->LODResources[0].GetNumVertices();
								}
								HeavyActorScore += FMath::Max<int64>(SmVerts / 4, 1);
								++HeavyActorCompCount;
							}
						}
						else if (UDynamicMeshComponent* DMComp = Cast<UDynamicMeshComponent>(Prim))
						{
							if (DMComp->GetDynamicMesh() != nullptr)
							{
								HeavyActorScore += 256ll;
								++HeavyActorCompCount;
							}
						}

						if (bHasDeformer && Skinned)
						{
							const int32 Verts = GetSkinnedMeshLod0VertexCount(Skinned);
							++Inv.ActiveMeshDeformerCount;
							Inv.ActiveMeshDeformerVertices += Verts;
							Inv.MeshDeformerComponents.Add(Skinned);
							if (!bInFrustum)
							{
								++Inv.OffscreenActiveDeformerCount;
								Inv.OffscreenActiveDeformerVertices += Verts;
								Inv.OutOfFrustumPrimitives.Add(Prim);
								RecordOffscreenActor(Act);
							}
						}

						if (bIsCloth)
						{
							++ActorSimCloth;
							Inv.ClothComponents.Add(Prim);
							if (!bInFrustum)
							{
								++Inv.OffscreenActiveClothCount;
								Inv.OutOfFrustumPrimitives.AddUnique(Prim);
								RecordOffscreenActor(Act);
							}
						}

						if (bIsGroom)
						{
							HeavyActorScore += 25000ll;
							++HeavyActorCompCount;
							Inv.GroomComponents.Add(Prim);
							if (!bInFrustum)
							{
								++Inv.OffscreenActiveGroomCount;
								Inv.OutOfFrustumPrimitives.AddUnique(Prim);
								RecordOffscreenActor(Act);
							}
						}

						if (bIsNiagara && Prim->IsActive())
						{
							HeavyActorScore += 15000ll;
							++HeavyActorCompCount;
							Inv.NiagaraComponents.Add(Prim);
							if (!bInFrustum)
							{
								++Inv.OffscreenActiveVfxCount;
								Inv.OutOfFrustumPrimitives.AddUnique(Prim);
								RecordOffscreenActor(Act);
							}
						}
					}
				}

				if (ActorTickComps > 0 || ActorSimCloth > 0)
				{
					FTickingActorRank TR;
					TR.DisplayName = ResolveActorDisplayName(Act);
					TR.ClassName = Act->GetClass() ? Act->GetClass()->GetName() : TEXT("Actor");
					TR.TickingComps = ActorTickComps;
					TR.SimClothComps = ActorSimCloth;
					TR.PrimaryTickGroup = TickGroupToShortName(DominantTG);
					TR.Score = ActorSimCloth * 50 + ActorTickComps;
					TickingActors.Add(MoveTemp(TR));
				}

				if (HeavyActorScore > 0 && HeavyActorCompCount > 0)
				{
					FSceneActiveInventory::FCandidateHeavyActor Cand;
					Cand.Actor = Act;
					Cand.DisplayName = ResolveActorDisplayName(Act);
					Cand.Score = HeavyActorScore;
					Cand.ComponentCount = HeavyActorCompCount;
					Inv.HeavyActorCandidates.Add(MoveTemp(Cand));
				}

				if (!bActorVisible)
				{
					continue;
				}

				TInlineComponentArray<ULightComponent*> Lights(Act);
				for (ULightComponent* Light : Lights)
				{
					if (!IsValid(Light) || !Light->IsRegistered() || !Light->IsVisible() || !Light->bAffectsWorld)
					{
						continue;
					}
					if (bIsPieOrGameWorld && Light->bHiddenInGame)
					{
						continue;
					}
					if (Light->Mobility == EComponentMobility::Static)
					{
						continue;
					}
					if (!Light->CastShadows || !Light->CastDynamicShadows)
					{
						continue;
					}

					Inv.DynamicShadowLightComponents.Add(Light);

					// Directional lights have global influence; local lights expose their attenuation sphere via GetBoundingSphere().
					const bool bIsLocalLight = (Light->GetLightType() != LightType_Directional);
					if (bIsLocalLight)
					{
						const FSphere LightSphere = Light->GetBoundingSphere();
						if (LightSphere.W > 1.0 && LightSphere.W < 1.0e7 &&
							!CameraFrustum.IntersectSphere(LightSphere.Center, static_cast<float>(LightSphere.W)))
						{
							++Inv.OffscreenActiveShadowLightCount;
							Inv.OutOfFrustumShadowLights.Add(Light);
							RecordOffscreenActor(Act);
						}
					}
				}
			}

			Inv.OffscreenActiveActorNames.Sort();
			Inv.HiddenSimulatingActorNames.Sort();
			Inv.HeavyActorCandidates.Sort([](const FSceneActiveInventory::FCandidateHeavyActor& A, const FSceneActiveInventory::FCandidateHeavyActor& B)
			{
				if (A.Score != B.Score)
				{
					return A.Score > B.Score;
				}
				return A.DisplayName < B.DisplayName;
			});

			TickingActors.Sort([](const FTickingActorRank& A, const FTickingActorRank& B)
			{
				if (A.Score != B.Score)
				{
					return A.Score > B.Score;
				}
				return A.DisplayName < B.DisplayName;
			});

			TArray<FString> SummaryParts;
			const int32 TopTickLimit = FMath::Min(3, TickingActors.Num());
			for (int32 i = 0; i < TopTickLimit; ++i)
			{
				const FTickingActorRank& T = TickingActors[i];
				SummaryParts.Add(FString::Printf(
					TEXT("%s(%s,Tick=%d,Cloth=%d,TG=%s)"),
					*T.DisplayName,
					*T.ClassName,
					T.TickingComps,
					T.SimClothComps,
					*T.PrimaryTickGroup));
			}
#if STATS
			if (const FGameThreadStatsData* LatestStats = FLatestGameThreadStatsData::Get().Latest)
			{
				FString TopStatName;
				double TopStatMs = 0.0;
				for (const FActiveStatGroupInfo& GroupInfo : LatestStats->ActiveStatGroups)
				{
					for (const FComplexStatMessage& Msg : GroupInfo.FlatAggregate)
					{
						if (Msg.NameAndInfo.GetField<EStatDataType>() == EStatDataType::ST_int64 &&
							Msg.NameAndInfo.GetFlag(EStatMetaFlags::IsCycle))
						{
							const double AvgMs = FPlatformTime::ToMilliseconds64(Msg.GetValue_Duration(EComplexStatField::IncAve));
							if (AvgMs > TopStatMs && AvgMs < 10000.0)
							{
								const FString Desc = Msg.GetDescription();
								if (!Desc.Contains(TEXT("FrameTime")) && !Desc.Contains(TEXT("Total")))
								{
									TopStatMs = AvgMs;
									TopStatName = Desc.IsEmpty() ? Msg.GetShortName().ToString() : Desc;
								}
							}
						}
					}
				}
				if (TopStatMs >= 0.5 && !TopStatName.IsEmpty())
				{
					SummaryParts.Add(FString::Printf(TEXT("TopGTStat=%s(%.2fms)"), *TopStatName, TopStatMs));
				}
			}
#endif
			Inv.TopTickingActorSummary = FString::Join(SummaryParts, TEXT("; "));
			return Inv;
		}

		struct FFrameTimingBatch
		{
			TArray<float> FrameMs;
			TArray<float> GameThreadMs;
			TArray<float> RenderThreadMs;
			TArray<float> RhiThreadMs;
			TArray<float> GpuMs;
			// FIFO queue of all EOP hardware GPU frame times observed across the batch so coincident completions are never dropped.
			TArray<float> CollectedGpuMs;
			/** World time (ms) advanced by each measured frame; 0 when the world was not stepped. */
			TArray<float> StepMs;
			float LatestGpuMs = 0.0f;
			int32 LastDrawCalls = 0;
			int32 LastPrimitives = 0;
			bool bWorldInvalidated = false;
			const TCHAR* GpuTimeSource = TEXT("None");
		};

		// Ticks one component's animation and cloth in a world that is not playing. Mirrors the other cloth lenses: the
		// level itself is never ticked, so no gameplay runs in the user's open map.
		static void StepComponentSimulation(const TWeakObjectPtr<UPrimitiveComponent>& WeakTarget, float DeltaSec)
		{
			UPrimitiveComponent* Target = WeakTarget.Get();
			if (!IsValid(Target) || !Target->IsRegistered() || !Target->IsComponentTickEnabled()) return;
			if (USkeletalMeshComponent* Skel = Cast<USkeletalMeshComponent>(Target))
			{
				if (!Skel->LeaderPoseComponent.IsValid() && (Skel->GetAnimInstance() != nullptr || Skel->GetPostProcessInstance() != nullptr))
				{
					Skel->TickAnimation(DeltaSec, false);
					if (!WeakTarget.IsValid()) return;
					Skel->RefreshBoneTransforms(nullptr);
					if (!WeakTarget.IsValid()) return;
					Skel->FinalizeBoneTransform();
					if (!WeakTarget.IsValid()) return;
				}
				if (!Skel->bDisableClothSimulation && !Skel->IsClothingSimulationSuspended() && Skel->GetClothingSimulationInteractor() != nullptr)
				{
					Skel->TickClothing(DeltaSec, Skel->ClothTickFunction);
					if (!WeakTarget.IsValid()) return;
					Skel->WaitForExistingParallelClothSimulation_GameThread();
				}
				Skel->MarkRenderDynamicDataDirty();
			}
			else if (IsChaosClothComponent(Target))
			{
				FScopedIntCVarOverrides LocalWait(/*bInFlushBeforeAndAfter=*/false);
				LocalWait.OverrideInt(TEXT("p.ClothPhysics.WaitForParallelClothTask"), 1);
				static_cast<UActorComponent*>(Target)->TickComponent(DeltaSec, LEVELTICK_All, &Target->PrimaryComponentTick);
				if (UPrimitiveComponent* After = WeakTarget.Get(); IsValid(After)) After->MarkRenderDynamicDataDirty();
			}
		}

		static void AdvanceWorldFrame(
			const TWeakObjectPtr<UWorld>& WeakWorld,
			const FResolvedCameraAndViewport& Ctx,
			USceneCaptureComponent2D* HeadlessCaptureComp,
			bool bHardwareRhi,
			bool bRecordTiming,
			FFrameTimingBatch* OutBatch,
			FRHIGPUFrameTimeHistory::FState* GpuHistoryState)
		{
			UWorld* World = WeakWorld.Get();
			if (!IsValid(World))
			{
				if (OutBatch)
				{
					OutBatch->bWorldInvalidated = true;
				}
				return;
			}

			const double WallStartSec = FPlatformTime::Seconds();
			// Always advance GFrameCounter (UWorld::Tick does not increment it; FViewport::Draw checks GFrameCounter).
			++GFrameCounter;
			const bool bHasInteractiveVP = (Ctx.ResolveLiveViewport() != nullptr);
			// FViewport::Draw already increments SceneFrameNumber; only increment manually for headless capture / NullRHI.
			if (!bHasInteractiveVP && World->Scene)
			{
				World->Scene->IncrementFrameNumber();
			}

			if (bHardwareRhi)
			{
				const uint64 FrameCounterSnap = GFrameCounter;
				ENQUEUE_RENDER_COMMAND(ADOPerfBeginFrame)(
					[FrameCounterSnap](FRHICommandListImmediate& RHICmdList)
					{
						GFrameCounterRenderThread = FrameCounterSnap;
						++GFrameNumberRenderThread;
						FCoreDelegates::OnBeginFrameRT.Broadcast();
					});
			}

			float StepSeconds = 0.0f;
			if (Ctx.bIsPieWorld && !World->IsPaused())
			{
				// Step PIE by what the last frame took, as real play does. Chaos Cloth runs more iterations on longer frames,
				// so a fixed 60 Hz step under-reports the cost of anything that already pulls the game below 60 FPS.
				StepSeconds = Ctx.NextStepSeconds;
				World->Tick(LEVELTICK_All, StepSeconds);
			}
			else
			{
				if (!Ctx.bIsPieWorld && Ctx.bStepTargetNow)
				{
					StepSeconds = 1.0f / 60.0f;
					StepComponentSimulation(Ctx.WeakStepTarget, StepSeconds);
					World = WeakWorld.Get();
				}
				if (IsValid(World))
				{
					World->SendAllEndOfFrameUpdates();
				}
			}

			// Re-verify World and viewport after live World->Tick() (gameplay could end PIE or travel maps).
			World = WeakWorld.Get();
			if (!IsValid(World))
			{
				if (bHardwareRhi)
				{
					ENQUEUE_RENDER_COMMAND(ADOPerfAbortEndFrame)(
						[](FRHICommandListImmediate& RHICmdList)
						{
							FCoreDelegates::OnEndFrameRT.Broadcast();
							RHICmdList.EndFrame();
						});
					FlushRenderingCommands();
				}
				if (OutBatch)
				{
					OutBatch->bWorldInvalidated = true;
				}
				return;
			}

			TSharedPtr<std::atomic<double>, ESPMode::ThreadSafe> RtElapsedMs;
			TSharedPtr<std::atomic<double>, ESPMode::ThreadSafe> RhiElapsedMs;
			const bool bMeasureRhiThread = bHardwareRhi && OutBatch != nullptr && IsRunningRHIInSeparateThread();
			if (bHardwareRhi && OutBatch != nullptr)
			{
				RtElapsedMs = MakeShared<std::atomic<double>, ESPMode::ThreadSafe>(0.0);
				if (bMeasureRhiThread)
				{
					RhiElapsedMs = MakeShared<std::atomic<double>, ESPMode::ThreadSafe>(0.0);
				}
			}

			if (bHardwareRhi)
			{
				if (RtElapsedMs.IsValid())
				{
					ENQUEUE_RENDER_COMMAND(ADOPerfRtStart)(
						[RtElapsedMs](FRHICommandListImmediate& RHICmdList)
						{
							RtElapsedMs->store(FPlatformTime::Seconds(), std::memory_order_relaxed);
						});
				}

				FViewport* LiveVP = Ctx.ResolveLiveViewport();
				if (LiveVP != nullptr)
				{
					LiveVP->Draw(/*bShouldPresent=*/true);
				}
				else if (IsValid(HeadlessCaptureComp))
				{
					HeadlessCaptureComp->CaptureScene();
				}

				ENQUEUE_RENDER_COMMAND(ADOPerfEndFrame)(
					[RtElapsedMs, RhiElapsedMs](FRHICommandListImmediate& RHICmdList)
					{
						const double RtNowSec = FPlatformTime::Seconds();
						if (RtElapsedMs.IsValid())
						{
							const double StartSec = RtElapsedMs->load(std::memory_order_relaxed);
							const double DurMs = (StartSec > 0.0) ? ((RtNowSec - StartSec) * 1000.0) : 0.0;
							RtElapsedMs->store(FMath::Max(0.0, DurMs), std::memory_order_relaxed);
						}
						FCoreDelegates::OnEndFrameRT.Broadcast();
						RHICmdList.EndFrame();
						if (RhiElapsedMs.IsValid())
						{
							// Measure race-free residual RHI thread drain time after RenderThread submission finishes.
							const double RhiWaitStartSec = FPlatformTime::Seconds();
							RHICmdList.ImmediateFlush(EImmediateFlushType::FlushRHIThread);
							const double RhiDrainMs = (FPlatformTime::Seconds() - RhiWaitStartSec) * 1000.0;
							RhiElapsedMs->store(FMath::Max(0.0, RhiDrainMs), std::memory_order_relaxed);
						}
					});
			}
			const double GtEndSec = FPlatformTime::Seconds();

			if (bHardwareRhi)
			{
				FlushRenderingCommands();
			}

			if (OutBatch != nullptr)
			{
				// Always use freshly measured per-frame thread times (GRenderThreadTime / GRHIThreadTime are only
				// updated inside FSlateRHIRenderer::DrawWindow_RenderThread, so reading them here would be stale!).
				const float FinalGtMs = static_cast<float>(FMath::Max(0.0, (GtEndSec - WallStartSec) * 1000.0));
				const float FinalRtMs = (bHardwareRhi && RtElapsedMs.IsValid())
					? static_cast<float>(RtElapsedMs->load(std::memory_order_relaxed))
					: 0.0f;
				const float FinalRhiMs = (bHardwareRhi && RhiElapsedMs.IsValid())
					? static_cast<float>(RhiElapsedMs->load(std::memory_order_relaxed))
					: 0.0f;

				if (bHardwareRhi && GpuHistoryState != nullptr)
				{
					// Collect every newly completed EOP GPU frame time in FIFO order (preserving 0.0 placeholders so FIFO alignment never shifts).
					uint64 PoppedCycles = 0;
					while (GpuHistoryState->PopFrameCycles(PoppedCycles) != FRHIGPUFrameTimeHistory::EResult::Empty)
					{
						const double Ms = FPlatformTime::ToMilliseconds64(PoppedCycles);
						if (Ms > 0.0) OutBatch->LatestGpuMs = static_cast<float>(Ms);
						if (bRecordTiming) OutBatch->CollectedGpuMs.Add(static_cast<float>(FMath::Max(0.0, Ms)));
					}
				}
				float StepGpuMs = OutBatch->LatestGpuMs;
				if (bHardwareRhi && StepGpuMs <= 0.0f)
				{
					// No per-frame GPU timings have arrived. Use the same fallback counter as the reported frame time.
					const uint32 RawCycles = RHIGetGPUFrameCycles(0);
					StepGpuMs = (RawCycles > 0) ? FPlatformTime::ToMilliseconds(RawCycles) : 0.0f;
				}
				Ctx.NextStepSeconds = ComputePlayStepSeconds(FinalGtMs, FinalRtMs, StepGpuMs, FinalRhiMs);
				if (!bRecordTiming)
				{
					return;
				}

				const double WallEndSec = FPlatformTime::Seconds();
				const float WallFrameMs = static_cast<float>(FMath::Max(0.0, (WallEndSec - WallStartSec) * 1000.0));
				const float CpuThreadMaxMs = FMath::Max(FinalGtMs, FMath::Max(FinalRtMs, FinalRhiMs));
				const float EffectiveFrameMs = bHardwareRhi
					? ((CpuThreadMaxMs > 0.01f) ? CpuThreadMaxMs : WallFrameMs)
					: FMath::Max(FinalGtMs, WallFrameMs);

				OutBatch->FrameMs.Add(EffectiveFrameMs);
				OutBatch->StepMs.Add(StepSeconds * 1000.0f);
				OutBatch->GameThreadMs.Add(FinalGtMs);
				OutBatch->RenderThreadMs.Add(FinalRtMs);
				OutBatch->RhiThreadMs.Add(FinalRhiMs);
				OutBatch->GpuMs.Add(0.0f);
				if (bHardwareRhi)
				{
					if (GNumDrawCallsRHI[0] > 0)
					{
						OutBatch->LastDrawCalls = GNumDrawCallsRHI[0];
					}
					if (GNumPrimitivesDrawnRHI[0] > 0)
					{
						OutBatch->LastPrimitives = GNumPrimitivesDrawnRHI[0];
					}
				}
			}
		}

		static FFrameTimingBatch RunTimingBatch(
			const TWeakObjectPtr<UWorld>& WeakWorld,
			const FResolvedCameraAndViewport& Ctx,
			USceneCaptureComponent2D* HeadlessCaptureComp,
			bool bHardwareRhi,
			int32 WarmupFrames,
			int32 SampleFrames)
		{
			FFrameTimingBatch Batch;
			Ctx.NextStepSeconds = 1.0f / 60.0f;
			FRHIGPUFrameTimeHistory::FState GpuHistoryState;
			if (bHardwareRhi)
			{
				uint64 DiscardCycles = 0;
				while (GpuHistoryState.PopFrameCycles(DiscardCycles) != FRHIGPUFrameTimeHistory::EResult::Empty)
				{
				}
			}

			// In PIE the step follows the frame time, so give it a few frames to settle before measuring.
			const int32 SettleFrames = Ctx.bIsPieWorld ? FMath::Max(WarmupFrames, 8) : WarmupFrames;
			for (int32 i = 0; i < SettleFrames; ++i)
			{
				AdvanceWorldFrame(WeakWorld, Ctx, HeadlessCaptureComp, bHardwareRhi, /*bRecordTiming=*/false, &Batch, &GpuHistoryState);
				if (Batch.bWorldInvalidated)
				{
					return Batch;
				}
			}
			if (bHardwareRhi)
			{
				// Drain GPU idle after warmup and wait for a brief EOP quiet window so prior-bucket or warmup GPU frames cannot bleed into measured samples.
				ENQUEUE_RENDER_COMMAND(ADOPerfDrainWarmupGpuIdle)(
					[](FRHICommandListImmediate& RHICmdList)
					{
						RHICmdList.SubmitAndBlockUntilGPUIdle();
					});
				FlushRenderingCommands();
				const double WarmupDrainStartSec = FPlatformTime::Seconds();
				const double WarmupDrainDeadlineSec = WarmupDrainStartSec + 0.015;
				double LastWarmupDrainSec = WarmupDrainStartSec;
				while (true)
				{
					uint64 DiscardCycles = 0;
					bool bDrainedAny = false;
					while (GpuHistoryState.PopFrameCycles(DiscardCycles) != FRHIGPUFrameTimeHistory::EResult::Empty)
					{
						bDrainedAny = true;
					}
					const double NowSec = FPlatformTime::Seconds();
					if (bDrainedAny)
					{
						LastWarmupDrainSec = NowSec;
					}
					if ((NowSec - LastWarmupDrainSec) >= 0.002 || NowSec >= WarmupDrainDeadlineSec)
					{
						break;
					}
					FPlatformProcess::Sleep(0.001f);
				}
			}

			Batch.FrameMs.Reserve(SampleFrames);
			Batch.GameThreadMs.Reserve(SampleFrames);
			Batch.RenderThreadMs.Reserve(SampleFrames);
			Batch.RhiThreadMs.Reserve(SampleFrames);
			Batch.GpuMs.Reserve(SampleFrames);

			for (int32 i = 0; i < SampleFrames; ++i)
			{
				AdvanceWorldFrame(WeakWorld, Ctx, HeadlessCaptureComp, bHardwareRhi, /*bRecordTiming=*/true, &Batch, &GpuHistoryState);
				if (Batch.bWorldInvalidated)
				{
					break;
				}
			}

			if (bHardwareRhi && !Batch.bWorldInvalidated)
			{
				ENQUEUE_RENDER_COMMAND(ADOPerfWaitGpuIdleAfterBatch)(
					[](FRHICommandListImmediate& RHICmdList)
					{
						RHICmdList.SubmitAndBlockUntilGPUIdle();
					});
				FlushRenderingCommands();

				// Harvest all remaining late-arriving EOP GPU frame timings in FIFO order (bounded up to 40 ms).
				// Require a 2 ms quiet window after reaching ExpectedCount so any final measured frame behind a stale
				// pre-batch sample still arrives before trailing-N retention slices off stale leading entries.
				const int32 ExpectedCount = Batch.FrameMs.Num();
				const double HarvestStartSec = FPlatformTime::Seconds();
				const double HarvestDeadlineSec = HarvestStartSec + 0.040;
				double LastArrivalSec = HarvestStartSec;
				while (true)
				{
					uint64 PoppedCycles = 0;
					bool bGotAny = false;
					while (GpuHistoryState.PopFrameCycles(PoppedCycles) != FRHIGPUFrameTimeHistory::EResult::Empty)
					{
						const float Ms = static_cast<float>(FMath::Max(0.0, FPlatformTime::ToMilliseconds64(PoppedCycles)));
						Batch.CollectedGpuMs.Add(Ms);
						bGotAny = true;
					}
					const double NowSec = FPlatformTime::Seconds();
					if (bGotAny)
					{
						LastArrivalSec = NowSec;
					}
					if ((Batch.CollectedGpuMs.Num() >= ExpectedCount && (NowSec - LastArrivalSec) >= 0.002) ||
						NowSec >= HarvestDeadlineSec)
					{
						break;
					}
					FPlatformProcess::Sleep(0.001f);
				}

				TArray<float> AlignedGpuMs;
				TArray<float> ValidGpuMs;
				if (Batch.CollectedGpuMs.Num() > 0 && Batch.FrameMs.Num() > 0)
				{
					// Keep the trailing N aligned samples if an extra pre-batch completion arrived after warmup drain.
					const int32 N = Batch.FrameMs.Num();
					const int32 StartIdx = FMath::Max(0, Batch.CollectedGpuMs.Num() - N);
					AlignedGpuMs.Reserve(Batch.CollectedGpuMs.Num() - StartIdx);
					ValidGpuMs.Reserve(Batch.CollectedGpuMs.Num() - StartIdx);
					for (int32 i = StartIdx; i < Batch.CollectedGpuMs.Num(); ++i)
					{
						const float G = Batch.CollectedGpuMs[i];
						AlignedGpuMs.Add(G);
						if (G > 0.0f)
						{
							ValidGpuMs.Add(G);
						}
					}
				}

				if (ValidGpuMs.Num() > 0 && Batch.FrameMs.Num() > 0)
				{
					// Floor any zero-cycle or still-unpaired slots with the observed median GPU time so partial EOP
					// arrival never mixes GPU-maxed frames with bare CPU-only outliers.
					const float ObservedMedianGpuMs = ComputePercentile(ValidGpuMs, 0.50f);
					const int32 N = Batch.FrameMs.Num();
					for (int32 i = 0; i < N; ++i)
					{
						const float SlotGpuMs = (i < AlignedGpuMs.Num() && AlignedGpuMs[i] > 0.0f)
							? AlignedGpuMs[i]
							: ObservedMedianGpuMs;
						Batch.FrameMs[i] = FMath::Max(Batch.FrameMs[i], SlotGpuMs);
					}
					Batch.GpuMs = MoveTemp(ValidGpuMs);
					Batch.GpuTimeSource = TEXT("PerFrame");
				}
				else
				{
					// Only fall back to RHIGetGPUFrameCycles(0) if zero EOP history samples arrived across the entire batch.
					const uint32 RawCycles = RHIGetGPUFrameCycles(0);
					const float FallbackGpuMs = (RawCycles > 0) ? FPlatformTime::ToMilliseconds(RawCycles) : 0.0f;
					if (FallbackGpuMs > 0.0f)
					{
						Batch.GpuTimeSource = TEXT("LastFrameCounter");
						for (int32 i = 0; i < Batch.GpuMs.Num(); ++i)
						{
							Batch.GpuMs[i] = FallbackGpuMs;
							Batch.FrameMs[i] = FMath::Max(Batch.FrameMs[i], FallbackGpuMs);
						}
					}
				}

				if (GNumDrawCallsRHI[0] > 0)
				{
					Batch.LastDrawCalls = GNumDrawCallsRHI[0];
				}
				if (GNumPrimitivesDrawnRHI[0] > 0)
				{
					Batch.LastPrimitives = GNumPrimitivesDrawnRHI[0];
				}
			}

			return Batch;
		}

#if WITH_PROFILEGPU
		static bool CaptureProfileGpuJsonForOneFrame(
			const TWeakObjectPtr<UWorld>& WeakWorld,
			const FResolvedCameraAndViewport& Ctx,
			USceneCaptureComponent2D* HeadlessCaptureComp,
			FString& OutProfileJson)
		{
			OutProfileJson.Reset();
			if (!WeakWorld.IsValid() || GUsingNullRHI || GDynamicRHI == nullptr || !FApp::CanEverRender())
			{
				return false;
			}

			// Suppress UE 5.9's default r.ProfileGPU.ShowUI=1 popup window (GPUProfiler.cpp:118) for the entire
			// capture + asynchronous EOP wait (EOP worker reads GCVarProfileGPU_ShowUI via GetValueOnAnyThread).
			FScopedIntCVarOverrides SuppressProfileUi(/*bInFlushBeforeAndAfter=*/false);
			SuppressProfileUi.OverrideIntIfNotEqual(TEXT("r.ProfileGPU.ShowUI"), 0);

			struct FProfileCaptureSyncState
			{
				FCriticalSection Mutex;
				FString CapturedJson;
				std::atomic<bool> bReceived { false };
			};

			TSharedPtr<FProfileCaptureSyncState, ESPMode::ThreadSafe> SyncState =
				MakeShared<FProfileCaptureSyncState, ESPMode::ThreadSafe>();

			ON_SCOPE_EXIT
			{
				UE::RHI::GPUProfiler::SetProfileCaptureCallback(nullptr);
			};

			// 1. Wait for any in-flight GPU work to finish, then arm ProfileNextFrame and close the preceding boundary
			//    BEFORE installing SetProfileCaptureCallback so a prior ProfileGPU frame cannot steal our callback.
			ENQUEUE_RENDER_COMMAND(ADOPerfDrainPreProfile)(
				[](FRHICommandListImmediate& RHICmdList)
				{
					RHICmdList.SubmitAndBlockUntilGPUIdle();
				});
			FlushRenderingCommands();

			UE::RHI::GPUProfiler::ProfileNextFrame();
			ENQUEUE_RENDER_COMMAND(ADOPerfArmProfileBoundary)(
				[](FRHICommandListImmediate& RHICmdList)
				{
					RHICmdList.EndFrame();
					RHICmdList.SubmitAndBlockUntilGPUIdle();
				});
			FlushRenderingCommands();

			// 2. Install one-shot callback strictly for the upcoming profiled frame.
			UE::RHI::GPUProfiler::SetProfileCaptureCallback(
				[SyncState](FString&& InJson)
				{
					FScopeLock Lock(&SyncState->Mutex);
					SyncState->CapturedJson = MoveTemp(InJson);
					SyncState->bReceived.store(true, std::memory_order_release);
				});

			// 3. Render exactly one profiled frame (AdvanceWorldFrame issues BeginFrame -> Draw/Capture -> EndFrame).
			AdvanceWorldFrame(WeakWorld, Ctx, HeadlessCaptureComp, /*bHardwareRhi=*/true, /*bRecordTiming=*/false, nullptr, nullptr);

			ENQUEUE_RENDER_COMMAND(ADOPerfWaitProfileGpuIdle)(
				[](FRHICommandListImmediate& RHICmdList)
				{
					RHICmdList.SubmitAndBlockUntilGPUIdle();
				});
			FlushRenderingCommands();

			// 4. Wait bounded up to 2.5 s (early-exits in <= 2 ms once EOP worker completes) for slow 5-10 FPS scenes.
			const double WaitDeadlineSec = FPlatformTime::Seconds() + 2.5;
			while (!SyncState->bReceived.load(std::memory_order_acquire) && FPlatformTime::Seconds() < WaitDeadlineSec)
			{
				FPlatformProcess::Sleep(0.002f);
			}

			if (SyncState->bReceived.load(std::memory_order_acquire))
			{
				FScopeLock Lock(&SyncState->Mutex);
				OutProfileJson = SyncState->CapturedJson;
				return !OutProfileJson.IsEmpty();
			}
			return false;
		}
#endif // WITH_PROFILEGPU

		static void GetShaderComplexityPalette(TArray<FLinearColor>& OutPalette)
		{
			static const FLinearColor DefaultStops[9] = {
				FLinearColor(0.0f, 1.0f, 0.127f, 1.0f),
				FLinearColor(0.0f, 1.0f, 0.0f, 1.0f),
				FLinearColor(0.046f, 0.52f, 0.0f, 1.0f),
				FLinearColor(0.215f, 0.215f, 0.0f, 1.0f),
				FLinearColor(0.52f, 0.046f, 0.0f, 1.0f),
				FLinearColor(0.7f, 0.0f, 0.0f, 1.0f),
				FLinearColor(1.0f, 0.0f, 0.0f, 1.0f),
				FLinearColor(1.0f, 0.0f, 0.5f, 1.0f),
				FLinearColor(1.0f, 0.9f, 0.9f, 1.0f)
			};
			OutPalette.Reset();
			if (GEngine && GEngine->ShaderComplexityColors.Num() >= 9)
			{
				for (int32 i = 0; i < 9; ++i)
				{
					OutPalette.Add(GEngine->ShaderComplexityColors[i]);
				}
			}
			else
			{
				for (int32 i = 0; i < 9; ++i)
				{
					OutPalette.Add(DefaultStops[i]);
				}
			}
		}

		static FColor ColorizeShaderComplexityLinear(float Complexity01)
		{
			TArray<FLinearColor> Stops;
			GetShaderComplexityPalette(Stops);

			const float C = FMath::Clamp(Complexity01, 0.0f, 0.999f);
			// Mirrors UE 5.9 ShaderComplexityApplyPixelShader.usf:56-103 exact ColorizeComplexity ramp.
			const float Expanded = FMath::Min(static_cast<float>(Stops.Num() - 2), C * 18.0f);
			FLinearColor Low = Stops[0];
			FLinearColor High = Stops[1];
			float Frac = 0.0f;
			if (Expanded < 6.0f)
			{
				const int32 Idx = FMath::Clamp(FMath::FloorToInt(Expanded), 0, 5);
				Low = Stops[Idx];
				High = Stops[Idx + 1];
				Frac = Expanded - static_cast<float>(Idx);
			}
			else
			{
				const float HighExp = (C - (1.0f / 3.0f)) * 3.0f;
				if (HighExp <= 1.0f)
				{
					Low = Stops[6];
					High = Stops[7];
					Frac = FMath::Clamp(HighExp, 0.0f, 1.0f);
				}
				else
				{
					Low = Stops[7];
					High = Stops[8];
					Frac = FMath::Clamp(HighExp - 1.0f, 0.0f, 1.0f);
				}
			}
			const FLinearColor Blended = FMath::Lerp(Low, High, Frac);
			FColor Out = Blended.ToFColor(/*bSRGB=*/true);
			Out.A = 255;
			return Out;
		}

		static bool IsDebugViewSkyCheckerOrBlack(const FLinearColor& P)
		{
			// UE 5.9 ShaderComplexityApplyPixelShader.usf:180 draws neutral grey (0.22,0.22,0.22) / black (0,0,0) checkerboard on empty sky pixels.
			const float MaxCh = FMath::Max3(P.R, P.G, P.B);
			const float MinCh = FMath::Min3(P.R, P.G, P.B);
			return (MaxCh < 0.01f) || ((MaxCh - MinCh) < 0.02f && MaxCh <= 0.32f);
		}

		static int32 MatchNearestColorStop(const FLinearColor& Sample, const TArray<FLinearColor>& Palette)
		{
			if (Palette.Num() == 0)
			{
				return 0;
			}
			int32 BestIdx = 0;
			float BestDistSq = FLT_MAX;
			for (int32 i = 0; i < Palette.Num(); ++i)
			{
				const float Dr = Sample.R - Palette[i].R;
				const float Dg = Sample.G - Palette[i].G;
				const float Db = Sample.B - Palette[i].B;
				const float DistSq = Dr * Dr + Dg * Dg + Db * Db;
				if (DistSq < BestDistSq)
				{
					BestDistSq = DistSq;
					BestIdx = i;
				}
			}
			return BestIdx;
		}

		static void CaptureBeautyAndDebugHeatmaps(
			UWorld* World,
			const FResolvedCameraAndViewport& Ctx,
			int32 StripRes,
			bool bHardwareRhi,
			TArray<FColor>& OutBeautyPanel,
			TArray<FColor>& OutShaderPanel,
			TArray<FColor>& OutQuadPanel,
			float& OutShaderMeanNorm,
			float& OutShaderHotspotFrac,
			float& OutQuadMean,
			float& OutQuadHotspotFrac,
			bool& bOutShaderMeasured,
			bool& bOutQuadMeasured,
			bool& bOutShadersStillCompiling)
		{
			const int32 TileSize = StripRes;
			OutBeautyPanel.Init(FColor(10, 14, 18, 255), TileSize * TileSize);
			OutShaderPanel.Init(FColor(10, 14, 18, 255), TileSize * TileSize);
			OutQuadPanel.Init(FColor(10, 14, 18, 255), TileSize * TileSize);
			OutShaderMeanNorm = 0.0f;
			OutShaderHotspotFrac = 0.0f;
			OutQuadMean = 0.0f;
			OutQuadHotspotFrac = 0.0f;
			bOutShaderMeasured = false;
			bOutQuadMeasured = false;
			bOutShadersStillCompiling = false;

			if (!IsValid(World) || !bHardwareRhi || !World->Scene)
			{
				return;
			}

			// Match the timed viewport's aspect ratio so vertical FOV (and hotspot fractions) cover the exact profiled frustum,
			// letterboxing into the square StripRes x StripRes strip tiles without measuring off-viewport top/bottom pixels.
			// Guard RT width >= 192 px: UE 5.9 PostProcessVisualizeComplexity.cpp:193-202 divides (W - 128) / (ColorCount - 1)
			// when drawing the DVSM_QuadComplexity legend, which integer-divides to 0 and infinite-loops on W in [128, 137]!
			int32 DstW = TileSize;
			int32 DstH = TileSize;
			double Aspect = 1.0;
			if (Ctx.ViewportResolution.X > 0 && Ctx.ViewportResolution.Y > 0)
			{
				Aspect = static_cast<double>(Ctx.ViewportResolution.X) / static_cast<double>(Ctx.ViewportResolution.Y);
				if (Aspect >= 1.0)
				{
					DstW = TileSize;
					DstH = FMath::Clamp(FMath::RoundToInt32(static_cast<double>(TileSize) / Aspect), 32, TileSize);
				}
				else
				{
					DstH = TileSize;
					DstW = FMath::Clamp(FMath::RoundToInt32(static_cast<double>(TileSize) * Aspect), 32, TileSize);
				}
			}
			const int32 OffsetX = (TileSize - DstW) / 2;
			const int32 OffsetY = (TileSize - DstH) / 2;

			int32 W = DstW;
			int32 H = DstH;
			constexpr int32 MinSafeDebugCaptureWidth = 192;
			if (W < MinSafeDebugCaptureWidth)
			{
				W = MinSafeDebugCaptureWidth;
				H = FMath::Clamp(FMath::RoundToInt32(static_cast<double>(W) / FMath::Max(Aspect, 0.125)), 32, 1024);
			}

			auto BlitCaptureToLetterbox = [TileSize, DstW, DstH, OffsetX, OffsetY, W, H](const TArray<FColor>& SrcCap, TArray<FColor>& DstTile)
			{
				if (SrcCap.Num() != W * H)
				{
					return;
				}
				for (int32 dy = 0; dy < DstH; ++dy)
				{
					const int32 sy = (DstH == H) ? dy : FMath::Clamp((dy * H) / DstH, 0, H - 1);
					for (int32 dx = 0; dx < DstW; ++dx)
					{
						const int32 sx = (DstW == W) ? dx : FMath::Clamp((dx * W) / DstW, 0, W - 1);
						DstTile[(OffsetY + dy) * TileSize + (OffsetX + dx)] = SrcCap[sy * W + sx];
					}
				}
			};

			TStrongObjectPtr<UTextureRenderTarget2D> FloatRT(NewObject<UTextureRenderTarget2D>(GetTransientPackage(), NAME_None, RF_Transient));
			FloatRT->RenderTargetFormat = ETextureRenderTargetFormat::RTF_RGBA16f;
			FloatRT->ClearColor = FLinearColor::Black;
			FloatRT->bAutoGenerateMips = false;
			FloatRT->InitAutoFormat(W, H);
			FloatRT->UpdateResourceImmediate(true);

			TStrongObjectPtr<USceneCaptureComponent2D> CapComp(NewObject<USceneCaptureComponent2D>(World, NAME_None, RF_Transient));
			CapComp->ProjectionType = ECameraProjectionMode::Perspective;
			CapComp->FOVAngle = Ctx.FovDeg;
			CapComp->bCaptureEveryFrame = false;
			CapComp->bCaptureOnMovement = false;
			CapComp->bAlwaysPersistRenderingState = false;
			CapComp->TextureTarget = FloatRT.Get();
			CapComp->RegisterComponentWithWorld(World);
			CapComp->SetWorldLocationAndRotation(Ctx.CamLoc, Ctx.CamRot);

			ON_SCOPE_EXIT
			{
				if (CapComp.IsValid())
				{
					CapComp->TextureTarget = nullptr;
					CapComp->DestroyComponent();
				}
				if (FloatRT.IsValid())
				{
					FloatRT->ReleaseResource();
				}
				FlushRenderingCommands();
			};

			const FReadSurfaceDataFlags RawFloatFlags(RCM_MinMax, CubeFace_MAX);
			TArray<FLinearColor> Pixels;
			TArray<FColor> CapColorBuf;
			CapColorBuf.Init(FColor(10, 14, 18, 255), W * H);

			// 1. Beauty panel (SCS_FinalToneCurveHDR with project GI/Reflection + EV100-safe neutral exposure).
			{
				CapComp->CaptureSource = ESceneCaptureSource::SCS_FinalToneCurveHDR;
				CapComp->ShowFlags = FEngineShowFlags(ESFIM_Game);
				ApplyViewMode(VMI_Lit, /*bPerspective=*/true, CapComp->ShowFlags);
				CapComp->ShowFlags.SetMotionBlur(false);
				CapComp->PostProcessBlendWeight = 1.0f;
				FPostProcessSettings& PP = CapComp->PostProcessSettings;
				const int32 ProjectGi = GetCVarIntOrDefault(TEXT("r.DynamicGlobalIlluminationMethod"), 1);
				const int32 ProjectRefl = GetCVarIntOrDefault(TEXT("r.ReflectionMethod"), 1);
				PP.bOverride_DynamicGlobalIlluminationMethod = true;
				PP.DynamicGlobalIlluminationMethod = static_cast<EDynamicGlobalIlluminationMethod::Type>(FMath::Clamp(ProjectGi, 0, 3));
				PP.bOverride_ReflectionMethod = true;
				PP.ReflectionMethod = static_cast<EReflectionMethod::Type>(FMath::Clamp(ProjectRefl, 0, 2));
				PP.bOverride_AutoExposureMethod = true;
				PP.AutoExposureMethod = EAutoExposureMethod::AEM_Basic;
				const float NeutralLock = (GetCVarIntOrDefault(TEXT("r.DefaultFeature.AutoExposure.ExtendDefaultLuminanceRange"), 1) != 0) ? 0.0f : 1.0f;
				PP.bOverride_AutoExposureMinBrightness = true;
				PP.AutoExposureMinBrightness = NeutralLock;
				PP.bOverride_AutoExposureMaxBrightness = true;
				PP.AutoExposureMaxBrightness = NeutralLock;
				CapComp->bUseRayTracingIfEnabled = (GetCVarIntOrDefault(TEXT("r.RayTracing"), 0) != 0 && GetCVarIntOrDefault(TEXT("r.RayTracing.Enable"), 1) != 0);

				CapComp->CaptureScene();
				FlushRenderingCommands();
				if (FTextureRenderTargetResource* RTRes = FloatRT->GameThread_GetRenderTargetResource())
				{
					if (RTRes->ReadLinearColorPixels(Pixels, RawFloatFlags) && Pixels.Num() == W * H)
					{
						for (int32 i = 0; i < W * H; ++i)
						{
							FColor C = Pixels[i].ToFColor(/*bSRGB=*/true);
							C.A = 255;
							CapColorBuf[i] = C;
						}
						BlitCaptureToLetterbox(CapColorBuf, OutBeautyPanel);
					}
				}
			}

#if WITH_EDITOR
			// A mesh whose debug shader isn't compiled yet is left out of these views, which makes it look free. Drawing
			// each view once requests the shaders; then wait for them, within a limit, before taking the readings.
			if (GShaderCompilingManager != nullptr)
			{
				for (const EViewModeIndex Mode : { VMI_ShaderComplexity, VMI_QuadOverdraw })
				{
					CapComp->CaptureSource = ESceneCaptureSource::SCS_FinalColorLDR;
					CapComp->ShowFlags = FEngineShowFlags(ESFIM_Editor);
					ApplyViewMode(Mode, /*bPerspective=*/true, CapComp->ShowFlags);
					CapComp->PostProcessBlendWeight = 0.0f;
					CapComp->CaptureScene();
				}
				FlushRenderingCommands();
				bOutShadersStillCompiling = !WaitForShaders(30.0f);
			}
#endif

			// 2. Shader Complexity panel: raw float32 (PS/Budget, VS/Budget, Overdraw) via SCS_SceneColorHDR
			//    (zero HUD crosshair / bottom legend pollution!).
			{
				CapComp->CaptureSource = ESceneCaptureSource::SCS_SceneColorHDR;
				CapComp->ShowFlags = FEngineShowFlags(ESFIM_Editor);
				ApplyViewMode(VMI_ShaderComplexity, /*bPerspective=*/true, CapComp->ShowFlags);
				CapComp->PostProcessBlendWeight = 0.0f;
				CapComp->CaptureScene();
				FlushRenderingCommands();

				bool bGotRawShaderComplexity = false;
				if (FTextureRenderTargetResource* RTRes = FloatRT->GameThread_GetRenderTargetResource())
				{
					if (RTRes->ReadLinearColorPixels(Pixels, RawFloatFlags) && Pixels.Num() == W * H)
					{
						double SumComplexity = 0.0;
						int32 ActivePx = 0;
						int32 HotPx = 0;
						float MaxRawR = 0.0f;
						for (int32 i = 0; i < W * H; ++i)
						{
							const float RawR = FMath::IsFinite(Pixels[i].R) ? FMath::Max(0.0f, Pixels[i].R) : 0.0f;
							MaxRawR = FMath::Max(MaxRawR, RawR);
							if (RawR > 1.0e-4f)
							{
								SumComplexity += static_cast<double>(RawR);
								++ActivePx;
								// Unreal's own ShaderComplexityApplyPixelShader.usf:59-60 defines 1/3 (0.3333) as pure red "Bad".
								if (RawR >= (1.0f / 3.0f))
								{
									++HotPx;
								}
								CapColorBuf[i] = ColorizeShaderComplexityLinear(RawR);
							}
							else
							{
								CapColorBuf[i] = FColor(10, 14, 18, 255);
							}
						}
						if (MaxRawR > 1.0e-4f && ActivePx > 0)
						{
							bGotRawShaderComplexity = true;
							bOutShaderMeasured = true;
							OutShaderMeanNorm = static_cast<float>(SumComplexity / static_cast<double>(ActivePx));
							OutShaderHotspotFrac = static_cast<float>(HotPx) / static_cast<float>(ActivePx);
							BlitCaptureToLetterbox(CapColorBuf, OutShaderPanel);
						}
					}
				}

				// Fallback via padded SCS_FinalColorLDR if platform/pipeline bypassed raw SceneColor debug write.
				if (!bGotRawShaderComplexity)
				{
					const int32 PadY = 96;
					const int32 TallH = H + PadY * 2;
					TStrongObjectPtr<UTextureRenderTarget2D> TallShaderRT(NewObject<UTextureRenderTarget2D>(GetTransientPackage(), NAME_None, RF_Transient));
					TallShaderRT->RenderTargetFormat = ETextureRenderTargetFormat::RTF_RGBA16f;
					TallShaderRT->ClearColor = FLinearColor::Black;
					TallShaderRT->bAutoGenerateMips = false;
					TallShaderRT->InitAutoFormat(W, TallH);
					TallShaderRT->UpdateResourceImmediate(true);
					ON_SCOPE_EXIT
					{
						if (CapComp.IsValid())
						{
							CapComp->TextureTarget = FloatRT.Get();
						}
						if (TallShaderRT.IsValid())
						{
							TallShaderRT->ReleaseResource();
						}
						FlushRenderingCommands();
					};

					CapComp->TextureTarget = TallShaderRT.Get();
					CapComp->CaptureSource = ESceneCaptureSource::SCS_FinalColorLDR;
					CapComp->ShowFlags = FEngineShowFlags(ESFIM_Editor);
					ApplyViewMode(VMI_ShaderComplexity, /*bPerspective=*/true, CapComp->ShowFlags);
					CapComp->CaptureScene();
					FlushRenderingCommands();
					if (FTextureRenderTargetResource* RTRes = TallShaderRT->GameThread_GetRenderTargetResource())
					{
						if (RTRes->ReadLinearColorPixels(Pixels, RawFloatFlags) && Pixels.Num() == W * TallH)
						{
							TArray<FLinearColor> Palette;
							GetShaderComplexityPalette(Palette);
							const int32 Cx = W / 2;
							const int32 Cy = H / 2;
							double SumNorm = 0.0;
							int32 ActivePx = 0;
							int32 HotPx = 0;
							for (int32 y = 0; y < H; ++y)
							{
								const int32 SrcY = y + PadY;
								for (int32 x = 0; x < W; ++x)
								{
									const FLinearColor& P = Pixels[SrcY * W + x];
									const int32 CapIdx = y * W + x;
									if (IsDebugViewSkyCheckerOrBlack(P))
									{
										CapColorBuf[CapIdx] = FColor(10, 14, 18, 255);
										continue;
									}
									FColor C = P.ToFColor(/*bSRGB=*/true);
									C.A = 255;
									CapColorBuf[CapIdx] = C;
									if (FMath::Abs(x - Cx) <= 18 && FMath::Abs(y - Cy) <= 18)
									{
										continue;
									}
									const int32 StopIdx = MatchNearestColorStop(P, Palette);
									const float EstNorm = (StopIdx <= 6)
										? (static_cast<float>(StopIdx) / 18.0f)
										: ((1.0f / 3.0f) + static_cast<float>(StopIdx - 6) / 3.0f);
									SumNorm += static_cast<double>(EstNorm);
									++ActivePx;
									if (StopIdx >= 6)
									{
										++HotPx;
									}
								}
							}
							BlitCaptureToLetterbox(CapColorBuf, OutShaderPanel);
							if (ActivePx > 0)
							{
								bOutShaderMeasured = true;
								OutShaderMeanNorm = static_cast<float>(SumNorm / static_cast<double>(ActivePx));
								OutShaderHotspotFrac = static_cast<float>(HotPx) / static_cast<float>(ActivePx);
							}
						}
					}
				}
			}

			// 3. Quad Overdraw panel via SCS_FinalColorLDR (AddVisualizeComplexityPass reads QuadOverdrawBuffer).
			//    UE 5.9 perspective FOVAngle is horizontal, so rendering W x (H + 192) keeps identical focal length
			//    while pushing UE's bottom 96 px legend bar completely outside the centered [96 .. 96+H) crop.
			{
				const int32 PadY = 96;
				const int32 TallH = H + PadY * 2;
				TStrongObjectPtr<UTextureRenderTarget2D> TallQuadRT(NewObject<UTextureRenderTarget2D>(GetTransientPackage(), NAME_None, RF_Transient));
				TallQuadRT->RenderTargetFormat = ETextureRenderTargetFormat::RTF_RGBA16f;
				TallQuadRT->ClearColor = FLinearColor::Black;
				TallQuadRT->bAutoGenerateMips = false;
				TallQuadRT->InitAutoFormat(W, TallH);
				TallQuadRT->UpdateResourceImmediate(true);
				ON_SCOPE_EXIT
				{
					if (CapComp.IsValid())
					{
						CapComp->TextureTarget = FloatRT.Get();
					}
					if (TallQuadRT.IsValid())
					{
						TallQuadRT->ReleaseResource();
					}
					FlushRenderingCommands();
				};

				CapComp->TextureTarget = TallQuadRT.Get();
				CapComp->CaptureSource = ESceneCaptureSource::SCS_FinalColorLDR;
				CapComp->ShowFlags = FEngineShowFlags(ESFIM_Editor);
				ApplyViewMode(VMI_QuadOverdraw, /*bPerspective=*/true, CapComp->ShowFlags);
				CapComp->PostProcessBlendWeight = 0.0f;
				CapComp->CaptureScene();
				FlushRenderingCommands();

				if (FTextureRenderTargetResource* RTRes = TallQuadRT->GameThread_GetRenderTargetResource())
				{
					if (RTRes->ReadLinearColorPixels(Pixels, RawFloatFlags) && Pixels.Num() == W * TallH)
					{
						TArray<FLinearColor> QuadPalette;
						if (GEngine && GEngine->QuadComplexityColors.Num() >= 11)
						{
							QuadPalette = GEngine->QuadComplexityColors;
						}
						else
						{
							QuadPalette = {
								FLinearColor(0.0f, 0.0f, 0.0f, 1.0f),
								FLinearColor(0.0f, 0.0f, 0.4f, 1.0f),
								FLinearColor(0.0f, 0.3f, 1.0f, 1.0f),
								FLinearColor(0.0f, 0.7f, 0.4f, 1.0f),
								FLinearColor(0.0f, 1.0f, 0.0f, 1.0f),
								FLinearColor(0.8f, 0.8f, 0.0f, 1.0f),
								FLinearColor(1.0f, 0.3f, 0.0f, 1.0f),
								FLinearColor(0.7f, 0.0f, 0.0f, 1.0f),
								FLinearColor(0.5f, 0.0f, 0.5f, 1.0f),
								FLinearColor(0.7f, 0.3f, 0.7f, 1.0f),
								FLinearColor(1.0f, 0.9f, 0.9f, 1.0f)
							};
						}

						const int32 Cx = W / 2;
						const int32 Cy = H / 2;
						double SumOverdraw = 0.0;
						int32 ActivePx = 0;
						int32 HotPx = 0;

						for (int32 y = 0; y < H; ++y)
						{
							const int32 SrcY = y + PadY;
							for (int32 x = 0; x < W; ++x)
							{
								const FLinearColor& P = Pixels[SrcY * W + x];
								const int32 CapIdx = y * W + x;
								if (IsDebugViewSkyCheckerOrBlack(P))
								{
									CapColorBuf[CapIdx] = FColor(10, 14, 18, 255);
									continue;
								}

								FColor C = P.ToFColor(/*bSRGB=*/true);
								C.A = 255;
								CapColorBuf[CapIdx] = C;

								// Exclude UE's center white crosshair (+-18 px around center) from metrics.
								if (FMath::Abs(x - Cx) <= 18 && FMath::Abs(y - Cy) <= 18)
								{
									continue;
								}
								const int32 StopIdx = MatchNearestColorStop(P, QuadPalette);
								if (StopIdx > 0)
								{
									SumOverdraw += static_cast<double>(StopIdx);
									++ActivePx;
									// Stop >= 6 (orange -> red -> purple -> white = >= 6x quad overdraw).
									if (StopIdx >= 6)
									{
										++HotPx;
									}
								}
							}
						}

						BlitCaptureToLetterbox(CapColorBuf, OutQuadPanel);
						if (ActivePx > 0)
						{
							bOutQuadMeasured = true;
							OutQuadMean = static_cast<float>(SumOverdraw / static_cast<double>(ActivePx));
							OutQuadHotspotFrac = static_cast<float>(HotPx) / static_cast<float>(ActivePx);
						}
					}
				}
			}
		}

		static void FillRectSolid(
			TArray<FColor>& Canvas,
			int32 CanvasW,
			int32 CanvasH,
			int32 MinX,
			int32 MinY,
			int32 MaxX,
			int32 MaxY,
			const FColor& Color)
		{
			const int32 X0 = FMath::Clamp(MinX, 0, CanvasW);
			const int32 X1 = FMath::Clamp(MaxX, 0, CanvasW);
			const int32 Y0 = FMath::Clamp(MinY, 0, CanvasH);
			const int32 Y1 = FMath::Clamp(MaxY, 0, CanvasH);
			for (int32 y = Y0; y < Y1; ++y)
			{
				FColor* Row = Canvas.GetData() + y * CanvasW;
				for (int32 x = X0; x < X1; ++x)
				{
					Row[x] = Color;
				}
			}
		}

		static FString TruncateAsciiLabel(const FString& In, int32 MaxChars)
		{
			if (In.Len() <= MaxChars)
			{
				return In;
			}
			return (MaxChars > 3) ? (In.Left(MaxChars - 2) + TEXT("..")) : In.Left(MaxChars);
		}

		static bool ComposePerfOpticsDiagnosticStripPng(
			const FString& OutputPngPath,
			int32 PanelRes,
			const TArray<FColor>& BeautyPanel,
			const TArray<FColor>& ShaderPanel,
			const TArray<FColor>& QuadPanel,
			const FPerfOpticsReport& Report,
			const FPerfOpticsConfig& Config)
		{
			if (OutputPngPath.IsEmpty() || PanelRes < 128)
			{
				return false;
			}

			const int32 HeaderH = 26;
			const int32 FooterH = 38;
			const int32 Gap = 4;
			const int32 CanvasW = 4 * PanelRes + 3 * Gap;
			const int32 CanvasH = HeaderH + PanelRes + FooterH;
			const int32 HeaderScale = (PanelRes >= 360) ? 2 : 1;
			const int32 HeaderCharW = 6 * HeaderScale;
			const int32 MaxHeaderChars = FMath::Max((PanelRes - 16) / HeaderCharW, 10);
			const int32 HeaderTextY = (HeaderScale == 2) ? 6 : 9;

			TArray<FColor> Canvas;
			Canvas.Init(FColor(14, 17, 23, 255), CanvasW * CanvasH);

			auto BlitPanel = [&](int32 PanelIdx, const TArray<FColor>& Src, const FString& Title, const FColor& TitleColor)
			{
				const int32 Ox = PanelIdx * (PanelRes + Gap);
				FillRectSolid(Canvas, CanvasW, CanvasH, Ox, 0, Ox + PanelRes, HeaderH, FColor(22, 27, 36, 255));
				DrawBitmapText(Canvas, CanvasW, CanvasH, TruncateAsciiLabel(Title, MaxHeaderChars), Ox + 8, HeaderTextY, TitleColor, HeaderScale);
				if (Src.Num() == PanelRes * PanelRes)
				{
					for (int32 y = 0; y < PanelRes; ++y)
					{
						FMemory::Memcpy(
							Canvas.GetData() + (HeaderH + y) * CanvasW + Ox,
							Src.GetData() + y * PanelRes,
							static_cast<SIZE_T>(PanelRes) * sizeof(FColor));
					}
				}
				DrawRectOutline(Canvas, CanvasW, CanvasH, Ox, HeaderH, Ox + PanelRes - 1, HeaderH + PanelRes - 1, FColor(55, 65, 82, 255), 1);
			};

			BlitPanel(0, BeautyPanel, FString::Printf(TEXT("1 BEAUTY [%s]"), *Report.ExecutionMode.ToUpper()), FColor(230, 238, 248, 255));
			BlitPanel(1, ShaderPanel, FString::Printf(TEXT("2 SHADER HOT %.0f%%"), Report.ShaderComplexityHotspotFraction * 100.0f),
				Report.ShaderComplexityHotspotFraction > Config.MaxShaderComplexityHotspotFraction ? FColor(255, 95, 95, 255) : FColor(125, 230, 155, 255));
			BlitPanel(2, QuadPanel, FString::Printf(TEXT("3 OVERDRAW HOT %.0f%%"), Report.QuadOverdrawHotspotFraction * 100.0f),
				Report.QuadOverdrawHotspotFraction > Config.MaxQuadOverdrawHotspotFraction ? FColor(255, 110, 85, 255) : FColor(135, 210, 255, 255));

			// Panel 4: Thread & Top GPU Self-Time Pass Bar Chart.
			{
				const int32 Ox = 3 * (PanelRes + Gap);
				const int32 Oy = HeaderH;
				FillRectSolid(Canvas, CanvasW, CanvasH, Ox, 0, Ox + PanelRes, HeaderH, FColor(22, 27, 36, 255));
				DrawBitmapText(Canvas, CanvasW, CanvasH, TruncateAsciiLabel(TEXT("4 THREADS & TOP GPU PASSES"), MaxHeaderChars), Ox + 8, HeaderTextY, FColor(245, 210, 110, 255), HeaderScale);
				FillRectSolid(Canvas, CanvasW, CanvasH, Ox, Oy, Ox + PanelRes, Oy + PanelRes, FColor(16, 20, 27, 255));

				const bool bHasBudget = (Config.MaxFrameTimeMs > 0.0f);
				const float MaxBarMs = FMath::Max3(bHasBudget ? (Config.MaxFrameTimeMs * 1.25f) : 16.67f, Report.P99FrameMs * 1.05f, 16.67f);
				const int32 LabelW = FMath::Min(86, PanelRes / 3);
				const int32 BarX0 = Ox + LabelW;
				const int32 BarMaxW = FMath::Max(PanelRes - LabelW - 14, 40);

				struct FThreadRow
				{
					const TCHAR* Name;
					float Ms;
					FColor Color;
				};
				const FThreadRow Threads[5] = {
					{ TEXT("FRAME"),  Report.MedianFrameMs,        (bHasBudget && Report.MedianFrameMs > Config.MaxFrameTimeMs) ? FColor(235, 65, 65, 255) : FColor(70, 205, 120, 255) },
					{ TEXT("GAME"),   Report.MedianGameThreadMs,   FColor(85, 175, 245, 255) },
					{ TEXT("RENDER"), Report.MedianRenderThreadMs, FColor(170, 120, 245, 255) },
					{ TEXT("RHI"),    Report.MedianRhiThreadMs,    FColor(240, 170, 75, 255) },
					{ TEXT("GPU"),    Report.MedianGpuMs,          (bHasBudget && Report.MedianGpuMs > Config.MaxFrameTimeMs) ? FColor(245, 85, 75, 255) : FColor(75, 225, 215, 255) }
				};

				int32 CurY = Oy + 12;
				for (int32 r = 0; r < 5; ++r)
				{
					DrawBitmapText(Canvas, CanvasW, CanvasH, Threads[r].Name, Ox + 8, CurY + 2, FColor(210, 220, 232, 255), 1);
					FillRectSolid(Canvas, CanvasW, CanvasH, BarX0, CurY, BarX0 + BarMaxW, CurY + 13, FColor(30, 36, 48, 255));
					const int32 FillW = FMath::Clamp(FMath::RoundToInt((Threads[r].Ms / MaxBarMs) * static_cast<float>(BarMaxW)), 0, BarMaxW);
					if (FillW > 0)
					{
						FillRectSolid(Canvas, CanvasW, CanvasH, BarX0, CurY, BarX0 + FillW, CurY + 13, Threads[r].Color);
					}
					DrawBitmapText(Canvas, CanvasW, CanvasH, FString::Printf(TEXT("%.1fms"), Threads[r].Ms), BarX0 + 4, CurY + 3, FColor(250, 250, 250, 255), 1);
					CurY += 18;
				}
				if (bHasBudget)
				{
					const int32 BudgetLineX = BarX0 + FMath::Clamp(FMath::RoundToInt((Config.MaxFrameTimeMs / MaxBarMs) * static_cast<float>(BarMaxW)), 1, BarMaxW);
					DrawLineSegment(Canvas, CanvasW, CanvasH, BudgetLineX, Oy + 8, BudgetLineX, CurY - 2, FColor(255, 75, 75, 255), 1);
					DrawBitmapText(Canvas, CanvasW, CanvasH, FString::Printf(TEXT("BUDGET %.1fms"), Config.MaxFrameTimeMs), FMath::Clamp(BudgetLineX - 42, Ox + 8, Ox + PanelRes - 90), CurY + 1, FColor(255, 115, 115, 255), 1);
					CurY += 16;
				}
				else
				{
					CurY += 6;
				}

				DrawLineSegment(Canvas, CanvasW, CanvasH, Ox + 8, CurY, Ox + PanelRes - 8, CurY, FColor(55, 65, 82, 255), 1);
				CurY += 8;

				const int32 MaxRowChars = FMath::Max((PanelRes - 16) / 6, 18);
				if (Report.TopPasses.Num() > 0)
				{
					DrawBitmapText(Canvas, CanvasW, CanvasH, TruncateAsciiLabel(FString::Printf(TEXT("TOP GPU SELF PASSES (TOT %.1fms)"), Report.TotalProfiledGpuMs), MaxRowChars), Ox + 8, CurY, FColor(235, 210, 120, 255), 1);
					CurY += 14;
					const float PassScaleMs = FMath::Max(Report.TotalProfiledGpuMs, 1.0f);
					const int32 MaxRows = FMath::Min(Report.TopPasses.Num(), 7);
					for (int32 i = 0; i < MaxRows && CurY + 20 < Oy + PanelRes - 10; ++i)
					{
						const FPerfGpuPassEntry& P = Report.TopPasses[i];
						const FColor BarCol = (Config.MaxSinglePassDominancePct > 0.0f && P.ShareOfGpuPct > Config.MaxSinglePassDominancePct)
							? FColor(235, 75, 75, 255)
							: ((P.ShareOfGpuPct > 20.0f) ? FColor(240, 175, 65, 255) : FColor(75, 195, 225, 255));
						const FString PassTitle = FString::Printf(
							TEXT("%s %.1fms (%.0f%% x%d)"),
							*TruncateAsciiLabel(P.EventName, FMath::Max(MaxRowChars - 18, 8)),
							P.ExclusiveSelfMs,
							P.ShareOfGpuPct,
							P.DispatchCount);
						DrawBitmapText(Canvas, CanvasW, CanvasH, TruncateAsciiLabel(PassTitle, MaxRowChars), Ox + 8, CurY, FColor(220, 228, 240, 255), 1);
						CurY += 9;
						FillRectSolid(Canvas, CanvasW, CanvasH, Ox + 8, CurY, Ox + PanelRes - 8, CurY + 7, FColor(30, 36, 48, 255));
						const int32 Pw = FMath::Clamp(FMath::RoundToInt((P.ExclusiveSelfMs / PassScaleMs) * static_cast<float>(PanelRes - 16)), 0, PanelRes - 16);
						if (Pw > 0)
						{
							FillRectSolid(Canvas, CanvasW, CanvasH, Ox + 8, CurY, Ox + 8 + Pw, CurY + 7, BarCol);
						}
						CurY += 12;
					}
				}
				else
				{
					DrawBitmapText(Canvas, CanvasW, CanvasH, TruncateAsciiLabel(TEXT("SCENE INVENTORY (NO GPU PROFILE)"), MaxRowChars), Ox + 8, CurY, FColor(180, 195, 215, 255), 1);
					CurY += 16;
					DrawBitmapText(Canvas, CanvasW, CanvasH, FString::Printf(TEXT("VISIBLE MESHES: %d"), Report.TotalVisibleMeshComponents), Ox + 8, CurY, FColor(215, 225, 238, 255), 1);
					CurY += 14;
					DrawBitmapText(Canvas, CanvasW, CanvasH, FString::Printf(TEXT("ACTIVE DEFORMERS: %d (%dV)"), Report.ActiveMeshDeformerCount, Report.ActiveMeshDeformerVertices), Ox + 8, CurY, FColor(215, 225, 238, 255), 1);
					CurY += 14;
					DrawBitmapText(Canvas, CanvasW, CanvasH, FString::Printf(TEXT("OFFSCREEN DEFORMERS: %d"), Report.OffscreenActiveDeformerCount), Ox + 8, CurY, FColor(255, 175, 95, 255), 1);
					CurY += 14;
					DrawBitmapText(Canvas, CanvasW, CanvasH, FString::Printf(TEXT("OFFSCREEN CLOTH/GROOM: %d/%d"), Report.OffscreenActiveClothCount, Report.OffscreenActiveGroomCount), Ox + 8, CurY, FColor(215, 225, 238, 255), 1);
				}

				if (Report.bRanSubsystemAblation && !Report.TopAblationCulprit.IsEmpty() && CurY + 14 < Oy + PanelRes - 4)
				{
					DrawBitmapText(
						Canvas,
						CanvasW,
						CanvasH,
						TruncateAsciiLabel(FString::Printf(TEXT("TOP ABLATION: %s"), *Report.TopAblationCulprit), MaxRowChars),
						Ox + 8,
						Oy + PanelRes - 14,
						FColor(255, 165, 90, 255),
						1);
				}

				DrawRectOutline(Canvas, CanvasW, CanvasH, Ox, Oy, Ox + PanelRes - 1, Oy + PanelRes - 1, FColor(55, 65, 82, 255), 1);
			}

			// Footer status banner.
			const int32 FootY = HeaderH + PanelRes;
			FillRectSolid(Canvas, CanvasW, CanvasH, 0, FootY, CanvasW, CanvasH, Report.bPassed ? FColor(18, 42, 28, 255) : FColor(58, 20, 22, 255));
			const int32 MaxFootChars = FMath::Max((CanvasW - 20) / 6, 40);
			const FString FooterLine1 = FString::Printf(
				TEXT("%s [%s] | %.1f FPS | p50=%.1fms p99=%.1fms (Hitch %.2fx) | GPU=%.1fms | Bot=%s | Draws=%d Prims=%d"),
				Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
				*Report.FailureCode,
				Report.MedianFps,
				Report.MedianFrameMs,
				Report.P99FrameMs,
				Report.HitchRatio,
				Report.MedianGpuMs,
				*Report.PrimaryBottleneckThread,
				Report.DrawCalls,
				Report.Primitives);
			const FString FooterLine2 = FString::Printf(
				TEXT("GPU=%s | Res=%dx%d SP=%.0f%% | Deformers=%d (Offscreen=%d) | VRAM=%.0f/%.0fMB | TexOver=%.1fMB | PSO=%d"),
				*TruncateAsciiLabel(Report.GpuAdapterName, 26),
				Report.ViewportResolution.X,
				Report.ViewportResolution.Y,
				Report.ScreenPercentage,
				Report.ActiveMeshDeformerCount,
				Report.OffscreenActiveDeformerCount,
				Report.VramUsedMb,
				Report.VramBudgetMb,
				Report.TextureStreamingOverBudgetMb,
				Report.PsoPrecompilesRemaining);
			DrawBitmapText(Canvas, CanvasW, CanvasH, TruncateAsciiLabel(FooterLine1, MaxFootChars), 10, FootY + 5, Report.bPassed ? FColor(150, 255, 185, 255) : FColor(255, 160, 150, 255), 1);
			DrawBitmapText(Canvas, CanvasW, CanvasH, TruncateAsciiLabel(FooterLine2, MaxFootChars), 10, FootY + 20, FColor(200, 212, 228, 255), 1);

			return SaveColorBufferToPng(FPaths::ConvertRelativePathToFull(OutputPngPath), CanvasW, CanvasH, Canvas);
		}

		struct FSavedPrimitiveState
		{
			TWeakObjectPtr<UPrimitiveComponent> Comp;
			bool bWasVisible = true;
			bool bWasTickEnabled = true;
			bool bWasNiagaraPaused = false;
			bool bTouchedNiagaraPause = false;
			bool bWasChaosClothSuspended = false;
			bool bTouchedChaosClothSuspend = false;
		};

		struct FSavedDeformerState
		{
			TWeakObjectPtr<USkinnedMeshComponent> Comp;
			bool bSavedSetMeshDeformer = false;
			bool bSavedAlwaysUseMeshDeformer = false;
			TWeakObjectPtr<UMeshDeformer> SavedDeformer;
			// Preserve the ORIGINAL MeshDeformerInstanceSettings object intact (including C++ ComponentResolver & subobjects).
			TStrongObjectPtr<UMeshDeformerInstanceSettings> SavedOriginalSettings;
		};

		struct FSavedClothState
		{
			TWeakObjectPtr<UPrimitiveComponent> Comp;
			bool bIsSkelMesh = false;
			bool bWasSuspended = false;
			bool bWasVisible = true;
			bool bWasTickEnabled = true;
		};

		struct FSavedLightState
		{
			TWeakObjectPtr<ULightComponent> Light;
			bool bWasVisible = true;
			bool bWasCastShadows = true;
		};

		static FPerfSubsystemAblationEntry RunAblationBucket(
			const FString& BucketName,
			int32 AffectedCount,
			float BaselineMedianFrameMs,
			float BaselineMedianGpuMs,
			float BaselineMedianGameThreadMs,
			const TWeakObjectPtr<UWorld>& WeakWorld,
			const FResolvedCameraAndViewport& Ctx,
			USceneCaptureComponent2D* HeadlessCaptureComp,
			bool bHardwareRhi,
			int32 AblationWarmup,
			int32 AblationSamples,
			TFunctionRef<void()> DisableFn,
			TFunctionRef<void()> RestoreFn,
			bool* OutWorldInvalidated = nullptr)
		{
			FPerfSubsystemAblationEntry Entry;
			Entry.BucketName = BucketName;
			Entry.AffectedComponentCount = AffectedCount;
			Entry.BaselineMedianFrameMs = BaselineMedianFrameMs;
			Entry.AblatedMedianFrameMs = BaselineMedianFrameMs;
			if (!WeakWorld.IsValid())
			{
				if (OutWorldInvalidated)
				{
					*OutWorldInvalidated = true;
				}
				return Entry;
			}
			if (AffectedCount <= 0)
			{
				return Entry;
			}

			ON_SCOPE_EXIT
			{
				RestoreFn();
				if (UWorld* W = WeakWorld.Get())
				{
					W->SendAllEndOfFrameUpdates();
				}
				if (bHardwareRhi)
				{
					FlushRenderingCommands();
				}
			};

			DisableFn();
			if (UWorld* W = WeakWorld.Get())
			{
				W->SendAllEndOfFrameUpdates();
			}
			if (bHardwareRhi)
			{
				FlushRenderingCommands();
			}

			const FFrameTimingBatch AblatedBatch = RunTimingBatch(
				WeakWorld, Ctx, HeadlessCaptureComp, bHardwareRhi, AblationWarmup, AblationSamples);
			if (AblatedBatch.bWorldInvalidated || !WeakWorld.IsValid() || AblatedBatch.FrameMs.Num() == 0)
			{
				if (OutWorldInvalidated)
				{
					*OutWorldInvalidated = true;
				}
				return Entry;
			}
			const float AblatedFrameMs = ComputePercentile(AblatedBatch.FrameMs, 0.50f);
			const float AblatedGpuMs = ComputePercentile(AblatedBatch.GpuMs, 0.50f);
			const float AblatedGtMs = ComputePercentile(AblatedBatch.GameThreadMs, 0.50f);

			Entry.AblatedMedianFrameMs = AblatedFrameMs;
			Entry.DeltaFrameMs = BaselineMedianFrameMs - AblatedFrameMs;
			Entry.DeltaGpuMs = BaselineMedianGpuMs - AblatedGpuMs;
			Entry.DeltaGameThreadMs = BaselineMedianGameThreadMs - AblatedGtMs;
			Entry.CostSharePct = (BaselineMedianFrameMs > 0.01f)
				? (FMath::Max(0.0f, Entry.DeltaFrameMs) / BaselineMedianFrameMs * 100.0f)
				: 0.0f;
			return Entry;
		}

		// Matches UE 5.9 LaunchEngineLoop.cpp:5657-5665:
		//   "Frame <digits>" or "Frame <digits> (CsvFrame <digits>)"
		// Returns true when the leading segment is a volatile frame token and outputs the remainder after '/' (or empty if standalone).
		static bool SplitVolatileFrameSegment(const FString& Path, FString& OutRemainder)
		{
			if (!Path.StartsWith(TEXT("Frame "), ESearchCase::CaseSensitive))
			{
				return false;
			}
			int32 Idx = 6;
			while (Idx < Path.Len() && FChar::IsDigit(Path[Idx]))
			{
				++Idx;
			}
			if (Idx == 6)
			{
				return false;
			}
			// Optional " (CsvFrame <digits>)" suffix when CSV profiler is active.
			if (Path.Mid(Idx).StartsWith(TEXT(" (CsvFrame "), ESearchCase::CaseSensitive))
			{
				int32 CsvIdx = Idx + 11;
				const int32 DigitsStart = CsvIdx;
				while (CsvIdx < Path.Len() && FChar::IsDigit(Path[CsvIdx]))
				{
					++CsvIdx;
				}
				if (CsvIdx > DigitsStart && CsvIdx < Path.Len() && Path[CsvIdx] == TEXT(')'))
				{
					Idx = CsvIdx + 1;
				}
			}
			if (Idx == Path.Len())
			{
				OutRemainder.Reset();
				return true;
			}
			if (Path[Idx] == TEXT('/'))
			{
				OutRemainder = Path.Mid(Idx + 1);
				return true;
			}
			return false;
		}

		static FString StripVolatileFramePrefix(const FString& Path)
		{
			FString Remainder;
			if (SplitVolatileFrameSegment(Path, Remainder))
			{
				return Remainder.IsEmpty() ? TEXT("Frame") : Remainder;
			}
			return Path;
		}

		/** "TSR 1280x720 -> 1280x720" becomes "TSR #x# -> #x#". */
		static FString StripSizes(const FString& Path)
		{
			FString Out;
			for (int32 i = 0; i < Path.Len();)
			{
				int32 x = i;
				while (x < Path.Len() && FChar::IsDigit(Path[x])) ++x;
				int32 End = x + 1;
				while (End < Path.Len() && FChar::IsDigit(Path[End])) ++End;
				if (x > i && x < Path.Len() && Path[x] == TEXT('x') && End > x + 1)
				{
					Out += TEXT("#x#");
					i = End;
					continue;
				}
				const int32 Next = FMath::Max(x, i + 1);
				Out += Path.Mid(i, Next - i);
				i = Next;
			}
			return Out;
		}
	} // namespace PerfOpticsInternal

	bool ParseProfileGpuJsonTree(
		const FString& ProfileGpuJson,
		float& OutTotalGpuMs,
		TArray<FPerfGpuPassEntry>& OutPasses,
		int32 MaxTopPasses,
		float* OutTruncatedPassFloorMs)
	{
		OutTotalGpuMs = 0.0f;
		OutPasses.Reset();
		if (OutTruncatedPassFloorMs)
		{
			*OutTruncatedPassFloorMs = 0.0f;
		}
		if (ProfileGpuJson.IsEmpty())
		{
			return false;
		}

		TArray<TSharedPtr<FJsonValue>> JsonArray;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(ProfileGpuJson);
		if (!FJsonSerializer::Deserialize(Reader, JsonArray) || JsonArray.Num() == 0)
		{
			return false;
		}

		struct FRawNode
		{
			FString EventName;
			FString FullPath;
			FString Queue;
			int32 Depth = 0;
			float InclusiveMs = 0.0f;
			float DirectChildrenMs = 0.0f;
		};

		TArray<FRawNode> Nodes;
		Nodes.Reserve(JsonArray.Num());
		for (const TSharedPtr<FJsonValue>& Val : JsonArray)
		{
			if (!Val.IsValid() || Val->Type != EJson::Object)
			{
				continue;
			}
			const TSharedPtr<FJsonObject> Obj = Val->AsObject();
			if (!Obj.IsValid())
			{
				continue;
			}
			FRawNode Node;
			Obj->TryGetStringField(TEXT("EventName"), Node.EventName);
			Obj->TryGetStringField(TEXT("FullPath"), Node.FullPath);
			Obj->TryGetStringField(TEXT("Queue"), Node.Queue);
			if (Node.Queue.IsEmpty())
			{
				Node.Queue = TEXT("Graphics");
			}
			double Dur = 0.0;
			Obj->TryGetNumberField(TEXT("GPUDurationMs"), Dur);
			Node.InclusiveMs = FMath::IsFinite(Dur) ? FMath::Max(0.0f, static_cast<float>(Dur)) : 0.0f;
			int32 Depth = 0;
			Obj->TryGetNumberField(TEXT("Depth"), Depth);
			Node.Depth = FMath::Max(0, Depth);
			Nodes.Add(MoveTemp(Node));
		}

		if (Nodes.Num() == 0)
		{
			return false;
		}

		// Compute exact direct-child sums from the pre-order DFS traversal per queue.
		TArray<int32> Stack;
		FString CurrentQueue;
		for (int32 i = 0; i < Nodes.Num(); ++i)
		{
			FRawNode& N = Nodes[i];
			if (N.Depth == 0 || N.Queue != CurrentQueue)
			{
				Stack.Reset();
				CurrentQueue = N.Queue;
			}
			while (Stack.Num() > 0 && Nodes[Stack.Last()].Depth >= N.Depth)
			{
				Stack.Pop();
			}
			if (Stack.Num() > 0)
			{
				Nodes[Stack.Last()].DirectChildrenMs += N.InclusiveMs;
			}
			Stack.Push(i);
		}

		TMap<FString, float> QueueRootTotals;
		TMap<FString, int32> AggIndexByKey;
		TArray<FPerfGpuPassEntry> Aggregated;

		float FallbackDepth1Total = 0.0f;
		float FallbackSelfTotal = 0.0f;

		for (const FRawNode& N : Nodes)
		{
			const float SelfMs = FMath::Max(0.0f, N.InclusiveMs - N.DirectChildrenMs);
			const bool bIsSyntheticRoot = (N.Depth == 0) || (N.EventName == TEXT("<root>"));
			if (bIsSyntheticRoot)
			{
				QueueRootTotals.FindOrAdd(N.Queue) += N.InclusiveMs;
				continue;
			}

			if (N.Depth == 1)
			{
				FallbackDepth1Total += N.InclusiveMs;
			}
			FallbackSelfTotal += SelfMs;

			const FString RawPath = N.FullPath.IsEmpty() ? N.EventName : N.FullPath;
			FString FrameRemainder;
			const bool bIsStandaloneFrameNode = PerfOpticsInternal::SplitVolatileFrameSegment(RawPath, FrameRemainder) && FrameRemainder.IsEmpty();
			const FString EffectivePath = PerfOpticsInternal::StripVolatileFramePrefix(RawPath);
			const FString EffectiveName = bIsStandaloneFrameNode ? TEXT("Frame") : N.EventName;
			const FString Key = N.Queue + TEXT("|") + EffectivePath;
			if (const int32* ExistingIdx = AggIndexByKey.Find(Key))
			{
				FPerfGpuPassEntry& E = Aggregated[*ExistingIdx];
				E.InclusiveMs += N.InclusiveMs;
				E.ExclusiveSelfMs += SelfMs;
				if (SelfMs > E.MaxSingleDispatchMs)
				{
					E.MaxSingleDispatchMs = SelfMs;
					E.WorstInstanceEventLabel = N.EventName;
				}
				E.DispatchCount += 1;
			}
			else
			{
				FPerfGpuPassEntry Entry;
				Entry.EventName = EffectiveName;
				Entry.FullPath = EffectivePath;
				Entry.Queue = N.Queue;
				Entry.Depth = N.Depth;
				Entry.InclusiveMs = N.InclusiveMs;
				Entry.ExclusiveSelfMs = SelfMs;
				Entry.MaxSingleDispatchMs = SelfMs;
				Entry.WorstInstanceEventLabel = N.EventName;
				Entry.DispatchCount = 1;
				const int32 NewIdx = Aggregated.Add(MoveTemp(Entry));
				AggIndexByKey.Add(Key, NewIdx);
			}
		}

		// Total GPU time is the max busy queue root (Graphics dominates; AsyncCompute overlaps in wall time).
		float MaxQueueRootMs = 0.0f;
		for (const TPair<FString, float>& Pair : QueueRootTotals)
		{
			MaxQueueRootMs = FMath::Max(MaxQueueRootMs, Pair.Value);
		}
		if (MaxQueueRootMs > 0.0f)
		{
			OutTotalGpuMs = MaxQueueRootMs;
		}
		else if (FallbackDepth1Total > 0.0f)
		{
			OutTotalGpuMs = FallbackDepth1Total;
		}
		else
		{
			OutTotalGpuMs = FallbackSelfTotal;
		}

		for (FPerfGpuPassEntry& E : Aggregated)
		{
			E.ShareOfGpuPct = (OutTotalGpuMs > 1.0e-4f)
				? FMath::Clamp((E.ExclusiveSelfMs / OutTotalGpuMs) * 100.0f, 0.0f, 100.0f)
				: 0.0f;
		}

		Aggregated.Sort([](const FPerfGpuPassEntry& A, const FPerfGpuPassEntry& B)
		{
			if (!FMath::IsNearlyEqual(A.ExclusiveSelfMs, B.ExclusiveSelfMs, 1.0e-4f))
			{
				return A.ExclusiveSelfMs > B.ExclusiveSelfMs;
			}
			if (!FMath::IsNearlyEqual(A.InclusiveMs, B.InclusiveMs, 1.0e-4f))
			{
				return A.InclusiveMs > B.InclusiveMs;
			}
			return A.FullPath < B.FullPath;
		});

		const int32 Limit = (MaxTopPasses > 0) ? FMath::Min(MaxTopPasses, Aggregated.Num()) : Aggregated.Num();
		if (OutTruncatedPassFloorMs)
		{
			*OutTruncatedPassFloorMs = (MaxTopPasses > 0 && Aggregated.Num() > MaxTopPasses)
				? FMath::Max(0.0f, Aggregated[MaxTopPasses].ExclusiveSelfMs)
				: 0.0f;
		}
		OutPasses.Reserve(Limit);
		for (int32 i = 0; i < Limit; ++i)
		{
			OutPasses.Add(MoveTemp(Aggregated[i]));
		}
		return true;
	}

	FString SerializePerfOpticsReportToJson(const FPerfOpticsReport& Report)
	{
		TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
		Root->SetBoolField(TEXT("passed"), Report.bPassed);
		Root->SetBoolField(TEXT("used_hardware_rhi"), Report.bUsedHardwareRhi);
		Root->SetStringField(TEXT("execution_mode"), Report.ExecutionMode);
		Root->SetStringField(TEXT("failure_code"), Report.FailureCode);

		TArray<TSharedPtr<FJsonValue>> CodesArr;
		for (const FString& C : Report.FailureCodes)
		{
			CodesArr.Add(MakeShared<FJsonValueString>(C));
		}
		Root->SetArrayField(TEXT("failure_codes"), CodesArr);

		Root->SetNumberField(TEXT("sampled_frame_count"), Report.SampledFrameCount);
		Root->SetNumberField(TEXT("median_frame_ms"), Report.MedianFrameMs);
		Root->SetNumberField(TEXT("mean_frame_ms"), Report.MeanFrameMs);
		Root->SetNumberField(TEXT("p90_frame_ms"), Report.P90FrameMs);
		Root->SetNumberField(TEXT("p99_frame_ms"), Report.P99FrameMs);
		Root->SetNumberField(TEXT("max_frame_ms"), Report.MaxFrameMs);
		Root->SetNumberField(TEXT("median_fps"), Report.MedianFps);
		Root->SetNumberField(TEXT("hitch_ratio"), Report.HitchRatio);

		Root->SetNumberField(TEXT("median_game_thread_ms"), Report.MedianGameThreadMs);
		Root->SetNumberField(TEXT("median_step_ms"), Report.MedianStepMs);
		Root->SetNumberField(TEXT("median_render_thread_ms"), Report.MedianRenderThreadMs);
		Root->SetNumberField(TEXT("median_rhi_thread_ms"), Report.MedianRhiThreadMs);
		Root->SetNumberField(TEXT("median_gpu_ms"), Report.MedianGpuMs);
		Root->SetStringField(TEXT("gpu_time_source"), Report.GpuTimeSource);
		Root->SetStringField(TEXT("primary_bottleneck_thread"), Report.PrimaryBottleneckThread);

		Root->SetNumberField(TEXT("total_profiled_gpu_ms"), Report.TotalProfiledGpuMs);
		Root->SetStringField(TEXT("top_self_pass_name"), Report.TopSelfPassName);
		Root->SetStringField(TEXT("top_self_pass_full_path"), Report.TopSelfPassFullPath);
		Root->SetNumberField(TEXT("top_self_pass_ms"), Report.TopSelfPassMs);
		Root->SetNumberField(TEXT("top_self_pass_dominance_pct"), Report.TopSelfPassDominancePct);
		Root->SetNumberField(TEXT("max_pass_dispatches_per_frame"), Report.MaxPassDispatchesPerFrame);
		Root->SetStringField(TEXT("most_dispatched_pass_name"), Report.MostDispatchedPassName);

		TArray<TSharedPtr<FJsonValue>> PassArr;
		for (const FPerfGpuPassEntry& P : Report.TopPasses)
		{
			TSharedRef<FJsonObject> Obj = MakeShared<FJsonObject>();
			Obj->SetStringField(TEXT("event_name"), P.EventName);
			Obj->SetStringField(TEXT("full_path"), P.FullPath);
			Obj->SetStringField(TEXT("queue"), P.Queue);
			Obj->SetNumberField(TEXT("depth"), P.Depth);
			Obj->SetNumberField(TEXT("inclusive_ms"), P.InclusiveMs);
			Obj->SetNumberField(TEXT("exclusive_self_ms"), P.ExclusiveSelfMs);
			Obj->SetNumberField(TEXT("max_single_dispatch_ms"), P.MaxSingleDispatchMs);
			Obj->SetStringField(TEXT("worst_instance_event_label"), P.WorstInstanceEventLabel);
			Obj->SetNumberField(TEXT("dispatch_count"), P.DispatchCount);
			Obj->SetNumberField(TEXT("share_of_gpu_pct"), P.ShareOfGpuPct);
			PassArr.Add(MakeShared<FJsonValueObject>(Obj));
		}
		Root->SetArrayField(TEXT("top_passes"), PassArr);
		Root->SetNumberField(TEXT("truncated_pass_floor_ms"), Report.TruncatedPassFloorMs);

		Root->SetNumberField(TEXT("draw_calls"), Report.DrawCalls);
		Root->SetNumberField(TEXT("primitives"), Report.Primitives);
		Root->SetNumberField(TEXT("vram_used_mb"), Report.VramUsedMb);
		Root->SetNumberField(TEXT("vram_budget_mb"), Report.VramBudgetMb);
		Root->SetNumberField(TEXT("texture_streaming_pool_budget_mb"), Report.TextureStreamingPoolBudgetMb);
		Root->SetNumberField(TEXT("texture_streaming_required_mb"), Report.TextureStreamingRequiredMb);
		Root->SetNumberField(TEXT("texture_streaming_over_budget_mb"), Report.TextureStreamingOverBudgetMb);
		Root->SetNumberField(TEXT("pso_precompiles_remaining"), Report.PsoPrecompilesRemaining);

		Root->SetNumberField(TEXT("shader_complexity_mean_normalized"), Report.ShaderComplexityMeanNormalized);
		Root->SetNumberField(TEXT("shader_complexity_hotspot_fraction"), Report.ShaderComplexityHotspotFraction);
		Root->SetNumberField(TEXT("quad_overdraw_mean"), Report.QuadOverdrawMean);
		Root->SetNumberField(TEXT("quad_overdraw_hotspot_fraction"), Report.QuadOverdrawHotspotFraction);
		Root->SetBoolField(TEXT("shader_complexity_measured"), Report.bShaderComplexityMeasured);
		Root->SetBoolField(TEXT("quad_overdraw_measured"), Report.bQuadOverdrawMeasured);
		TArray<TSharedPtr<FJsonValue>> WarningsArr;
		for (const FString& W : Report.Warnings)
		{
			WarningsArr.Add(MakeShared<FJsonValueString>(W));
		}
		Root->SetArrayField(TEXT("warnings"), WarningsArr);

		Root->SetNumberField(TEXT("total_visible_mesh_components"), Report.TotalVisibleMeshComponents);
		Root->SetNumberField(TEXT("active_mesh_deformer_count"), Report.ActiveMeshDeformerCount);
		Root->SetNumberField(TEXT("active_mesh_deformer_vertices"), Report.ActiveMeshDeformerVertices);
		Root->SetNumberField(TEXT("offscreen_active_deformer_count"), Report.OffscreenActiveDeformerCount);
		Root->SetNumberField(TEXT("offscreen_active_deformer_vertices"), Report.OffscreenActiveDeformerVertices);
		Root->SetNumberField(TEXT("offscreen_active_cloth_count"), Report.OffscreenActiveClothCount);
		Root->SetNumberField(TEXT("offscreen_active_groom_count"), Report.OffscreenActiveGroomCount);
		Root->SetNumberField(TEXT("offscreen_active_vfx_count"), Report.OffscreenActiveVfxCount);
		Root->SetNumberField(TEXT("offscreen_active_shadow_light_count"), Report.OffscreenActiveShadowLightCount);

		TArray<TSharedPtr<FJsonValue>> OffActorsArr;
		for (const FString& Name : Report.OffscreenActiveActorNames)
		{
			OffActorsArr.Add(MakeShared<FJsonValueString>(Name));
		}
		Root->SetArrayField(TEXT("offscreen_active_actor_names"), OffActorsArr);

		Root->SetNumberField(TEXT("hidden_simulating_cloth_count"), Report.HiddenSimulatingClothCount);
		TArray<TSharedPtr<FJsonValue>> HidActorsArr;
		for (const FString& Name : Report.HiddenSimulatingActorNames)
		{
			HidActorsArr.Add(MakeShared<FJsonValueString>(Name));
		}
		Root->SetArrayField(TEXT("hidden_simulating_actor_names"), HidActorsArr);
		Root->SetNumberField(TEXT("active_scene_view_extension_count"), Report.ActiveSceneViewExtensionCount);
		Root->SetNumberField(TEXT("active_ticking_component_count"), Report.ActiveTickingComponentCount);
		Root->SetStringField(TEXT("top_ticking_actor_summary"), Report.TopTickingActorSummary);
		Root->SetNumberField(TEXT("empty_sky_frame_ms"), Report.EmptySkyFrameMs);
		Root->SetNumberField(TEXT("empty_sky_gpu_ms"), Report.EmptySkyGpuMs);

		Root->SetBoolField(TEXT("ran_subsystem_ablation"), Report.bRanSubsystemAblation);
		Root->SetStringField(TEXT("top_ablation_culprit"), Report.TopAblationCulprit);
		Root->SetNumberField(TEXT("offscreen_ablation_delta_ms"), Report.OffscreenAblationDeltaMs);
		Root->SetNumberField(TEXT("offscreen_cost_fraction"), Report.OffscreenCostFraction);

		auto SerializeAblationArray = [](const TArray<FPerfSubsystemAblationEntry>& Entries) -> TArray<TSharedPtr<FJsonValue>>
		{
			TArray<TSharedPtr<FJsonValue>> Out;
			for (const FPerfSubsystemAblationEntry& A : Entries)
			{
				TSharedRef<FJsonObject> Obj = MakeShared<FJsonObject>();
				Obj->SetStringField(TEXT("bucket_name"), A.BucketName);
				Obj->SetNumberField(TEXT("affected_component_count"), A.AffectedComponentCount);
				Obj->SetNumberField(TEXT("baseline_median_frame_ms"), A.BaselineMedianFrameMs);
				Obj->SetNumberField(TEXT("ablated_median_frame_ms"), A.AblatedMedianFrameMs);
				Obj->SetNumberField(TEXT("delta_frame_ms"), A.DeltaFrameMs);
				Obj->SetNumberField(TEXT("delta_gpu_ms"), A.DeltaGpuMs);
				Obj->SetNumberField(TEXT("delta_game_thread_ms"), A.DeltaGameThreadMs);
				Obj->SetNumberField(TEXT("cost_share_pct"), A.CostSharePct);
				Out.Add(MakeShared<FJsonValueObject>(Obj));
			}
			return Out;
		};
		Root->SetArrayField(TEXT("ablation_results"), SerializeAblationArray(Report.AblationResults));
		Root->SetArrayField(TEXT("top_actor_costs"), SerializeAblationArray(Report.TopActorCosts));

		Root->SetStringField(TEXT("gpu_adapter_name"), Report.GpuAdapterName);
		Root->SetNumberField(TEXT("viewport_width"), Report.ViewportResolution.X);
		Root->SetNumberField(TEXT("viewport_height"), Report.ViewportResolution.Y);
		Root->SetStringField(TEXT("map_name"), Report.MapName);
		Root->SetNumberField(TEXT("camera_x"), Report.CameraLocation.X);
		Root->SetNumberField(TEXT("camera_y"), Report.CameraLocation.Y);
		Root->SetNumberField(TEXT("camera_z"), Report.CameraLocation.Z);
		Root->SetNumberField(TEXT("camera_pitch"), Report.CameraRotation.Pitch);
		Root->SetNumberField(TEXT("camera_yaw"), Report.CameraRotation.Yaw);
		Root->SetNumberField(TEXT("camera_roll"), Report.CameraRotation.Roll);
		Root->SetNumberField(TEXT("camera_fov_deg"), Report.CameraFovDeg);
		Root->SetNumberField(TEXT("screen_percentage"), Report.ScreenPercentage);
		Root->SetBoolField(TEXT("hwrt_enabled"), Report.bHwrtEnabled);
		Root->SetStringField(TEXT("scalability_summary"), Report.ScalabilitySummary);
		Root->SetStringField(TEXT("diagnostic_strip_png_path"), Report.DiagnosticStripPngPath);

		FString OutJson;
		const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&OutJson);
		FJsonSerializer::Serialize(Root, Writer);
		return OutJson;
	}

	bool DeserializePerfOpticsReportFromJson(
		const FString& JsonOrPath,
		FPerfOpticsReport& OutReport)
	{
		OutReport = FPerfOpticsReport();
		if (JsonOrPath.IsEmpty())
		{
			return false;
		}

		const FString Trimmed = JsonOrPath.TrimStartAndEnd();
		FString RawJson;
		if (Trimmed.StartsWith(TEXT("{")))
		{
			RawJson = Trimmed;
		}
		else
		{
			if (!FPaths::FileExists(Trimmed) || !FFileHelper::LoadFileToString(RawJson, *Trimmed))
			{
				return false;
			}
		}

		TSharedPtr<FJsonObject> Root;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(RawJson);
		if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
		{
			return false;
		}

		// Require core perf-optics schema keys so empty "{}" or unrelated JSON fails closed.
		double RequiredMedianFrame = 0.0;
		if (!Root->TryGetNumberField(TEXT("median_frame_ms"), RequiredMedianFrame) ||
			!FMath::IsFinite(RequiredMedianFrame) ||
			!Root->HasTypedField<EJson::String>(TEXT("execution_mode")))
		{
			return false;
		}

		auto ReadFloat = [&Root](const TCHAR* Key, float& Target)
		{
			double V = 0.0;
			if (Root->TryGetNumberField(Key, V) && FMath::IsFinite(V))
			{
				Target = static_cast<float>(V);
			}
		};
		auto ReadInt = [&Root](const TCHAR* Key, int32& Target)
		{
			int32 V = 0;
			if (Root->TryGetNumberField(Key, V))
			{
				Target = V;
			}
		};

		Root->TryGetBoolField(TEXT("passed"), OutReport.bPassed);
		Root->TryGetBoolField(TEXT("used_hardware_rhi"), OutReport.bUsedHardwareRhi);
		Root->TryGetStringField(TEXT("execution_mode"), OutReport.ExecutionMode);
		Root->TryGetStringField(TEXT("failure_code"), OutReport.FailureCode);
		const TArray<TSharedPtr<FJsonValue>>* CodesArr = nullptr;
		if (Root->TryGetArrayField(TEXT("failure_codes"), CodesArr))
		{
			for (const TSharedPtr<FJsonValue>& V : *CodesArr)
			{
				FString S;
				if (V.IsValid() && V->TryGetString(S))
				{
					OutReport.FailureCodes.Add(S);
				}
			}
		}

		ReadInt(TEXT("sampled_frame_count"), OutReport.SampledFrameCount);
		ReadFloat(TEXT("median_frame_ms"), OutReport.MedianFrameMs);
		ReadFloat(TEXT("mean_frame_ms"), OutReport.MeanFrameMs);
		ReadFloat(TEXT("p90_frame_ms"), OutReport.P90FrameMs);
		ReadFloat(TEXT("p99_frame_ms"), OutReport.P99FrameMs);
		ReadFloat(TEXT("max_frame_ms"), OutReport.MaxFrameMs);
		ReadFloat(TEXT("median_fps"), OutReport.MedianFps);
		ReadFloat(TEXT("hitch_ratio"), OutReport.HitchRatio);
		ReadFloat(TEXT("median_game_thread_ms"), OutReport.MedianGameThreadMs);
		ReadFloat(TEXT("median_step_ms"), OutReport.MedianStepMs);
		ReadFloat(TEXT("median_render_thread_ms"), OutReport.MedianRenderThreadMs);
		ReadFloat(TEXT("median_rhi_thread_ms"), OutReport.MedianRhiThreadMs);
		ReadFloat(TEXT("median_gpu_ms"), OutReport.MedianGpuMs);
		Root->TryGetStringField(TEXT("gpu_time_source"), OutReport.GpuTimeSource);
		Root->TryGetStringField(TEXT("primary_bottleneck_thread"), OutReport.PrimaryBottleneckThread);

		ReadFloat(TEXT("total_profiled_gpu_ms"), OutReport.TotalProfiledGpuMs);
		Root->TryGetStringField(TEXT("top_self_pass_name"), OutReport.TopSelfPassName);
		Root->TryGetStringField(TEXT("top_self_pass_full_path"), OutReport.TopSelfPassFullPath);
		ReadFloat(TEXT("top_self_pass_ms"), OutReport.TopSelfPassMs);
		ReadFloat(TEXT("top_self_pass_dominance_pct"), OutReport.TopSelfPassDominancePct);
		ReadInt(TEXT("max_pass_dispatches_per_frame"), OutReport.MaxPassDispatchesPerFrame);
		Root->TryGetStringField(TEXT("most_dispatched_pass_name"), OutReport.MostDispatchedPassName);

		ReadFloat(TEXT("truncated_pass_floor_ms"), OutReport.TruncatedPassFloorMs);
		const TArray<TSharedPtr<FJsonValue>>* PassArr = nullptr;
		if (Root->TryGetArrayField(TEXT("top_passes"), PassArr))
		{
			for (const TSharedPtr<FJsonValue>& V : *PassArr)
			{
				if (!V.IsValid() || V->Type != EJson::Object)
				{
					continue;
				}
				const TSharedPtr<FJsonObject> Obj = V->AsObject();
				FPerfGpuPassEntry P;
				Obj->TryGetStringField(TEXT("event_name"), P.EventName);
				Obj->TryGetStringField(TEXT("full_path"), P.FullPath);
				Obj->TryGetStringField(TEXT("queue"), P.Queue);
				Obj->TryGetNumberField(TEXT("depth"), P.Depth);
				double D = 0.0;
				if (Obj->TryGetNumberField(TEXT("inclusive_ms"), D) && FMath::IsFinite(D)) P.InclusiveMs = static_cast<float>(D);
				if (Obj->TryGetNumberField(TEXT("exclusive_self_ms"), D) && FMath::IsFinite(D)) P.ExclusiveSelfMs = static_cast<float>(D);
				if (Obj->TryGetNumberField(TEXT("max_single_dispatch_ms"), D) && FMath::IsFinite(D)) P.MaxSingleDispatchMs = static_cast<float>(D);
				Obj->TryGetStringField(TEXT("worst_instance_event_label"), P.WorstInstanceEventLabel);
				Obj->TryGetNumberField(TEXT("dispatch_count"), P.DispatchCount);
				if (Obj->TryGetNumberField(TEXT("share_of_gpu_pct"), D) && FMath::IsFinite(D)) P.ShareOfGpuPct = static_cast<float>(D);
				OutReport.TopPasses.Add(MoveTemp(P));
			}
		}

		ReadInt(TEXT("draw_calls"), OutReport.DrawCalls);
		ReadInt(TEXT("primitives"), OutReport.Primitives);
		ReadFloat(TEXT("vram_used_mb"), OutReport.VramUsedMb);
		ReadFloat(TEXT("vram_budget_mb"), OutReport.VramBudgetMb);
		ReadFloat(TEXT("texture_streaming_pool_budget_mb"), OutReport.TextureStreamingPoolBudgetMb);
		ReadFloat(TEXT("texture_streaming_required_mb"), OutReport.TextureStreamingRequiredMb);
		ReadFloat(TEXT("texture_streaming_over_budget_mb"), OutReport.TextureStreamingOverBudgetMb);
		ReadInt(TEXT("pso_precompiles_remaining"), OutReport.PsoPrecompilesRemaining);

		ReadFloat(TEXT("shader_complexity_mean_normalized"), OutReport.ShaderComplexityMeanNormalized);
		ReadFloat(TEXT("shader_complexity_hotspot_fraction"), OutReport.ShaderComplexityHotspotFraction);
		ReadFloat(TEXT("quad_overdraw_mean"), OutReport.QuadOverdrawMean);
		ReadFloat(TEXT("quad_overdraw_hotspot_fraction"), OutReport.QuadOverdrawHotspotFraction);
		// Older reports don't say; a reading above zero must have been measured.
		OutReport.bShaderComplexityMeasured = OutReport.ShaderComplexityMeanNormalized > 0.0f;
		OutReport.bQuadOverdrawMeasured = OutReport.QuadOverdrawMean > 0.0f;
		Root->TryGetBoolField(TEXT("shader_complexity_measured"), OutReport.bShaderComplexityMeasured);
		Root->TryGetBoolField(TEXT("quad_overdraw_measured"), OutReport.bQuadOverdrawMeasured);
		Root->TryGetStringArrayField(TEXT("warnings"), OutReport.Warnings);

		ReadInt(TEXT("total_visible_mesh_components"), OutReport.TotalVisibleMeshComponents);
		ReadInt(TEXT("active_mesh_deformer_count"), OutReport.ActiveMeshDeformerCount);
		ReadInt(TEXT("active_mesh_deformer_vertices"), OutReport.ActiveMeshDeformerVertices);
		ReadInt(TEXT("offscreen_active_deformer_count"), OutReport.OffscreenActiveDeformerCount);
		ReadInt(TEXT("offscreen_active_deformer_vertices"), OutReport.OffscreenActiveDeformerVertices);
		ReadInt(TEXT("offscreen_active_cloth_count"), OutReport.OffscreenActiveClothCount);
		ReadInt(TEXT("offscreen_active_groom_count"), OutReport.OffscreenActiveGroomCount);
		ReadInt(TEXT("offscreen_active_vfx_count"), OutReport.OffscreenActiveVfxCount);
		ReadInt(TEXT("offscreen_active_shadow_light_count"), OutReport.OffscreenActiveShadowLightCount);

		const TArray<TSharedPtr<FJsonValue>>* OffActorsArr = nullptr;
		if (Root->TryGetArrayField(TEXT("offscreen_active_actor_names"), OffActorsArr))
		{
			for (const TSharedPtr<FJsonValue>& V : *OffActorsArr)
			{
				FString Name;
				if (V.IsValid() && V->TryGetString(Name))
				{
					OutReport.OffscreenActiveActorNames.Add(MoveTemp(Name));
				}
			}
		}

		ReadInt(TEXT("hidden_simulating_cloth_count"), OutReport.HiddenSimulatingClothCount);
		const TArray<TSharedPtr<FJsonValue>>* HidActorsArr = nullptr;
		if (Root->TryGetArrayField(TEXT("hidden_simulating_actor_names"), HidActorsArr))
		{
			for (const TSharedPtr<FJsonValue>& V : *HidActorsArr)
			{
				FString Name;
				if (V.IsValid() && V->TryGetString(Name))
				{
					OutReport.HiddenSimulatingActorNames.Add(MoveTemp(Name));
				}
			}
		}
		ReadInt(TEXT("active_scene_view_extension_count"), OutReport.ActiveSceneViewExtensionCount);
		ReadInt(TEXT("active_ticking_component_count"), OutReport.ActiveTickingComponentCount);
		Root->TryGetStringField(TEXT("top_ticking_actor_summary"), OutReport.TopTickingActorSummary);
		ReadFloat(TEXT("empty_sky_frame_ms"), OutReport.EmptySkyFrameMs);
		ReadFloat(TEXT("empty_sky_gpu_ms"), OutReport.EmptySkyGpuMs);

		Root->TryGetBoolField(TEXT("ran_subsystem_ablation"), OutReport.bRanSubsystemAblation);
		Root->TryGetStringField(TEXT("top_ablation_culprit"), OutReport.TopAblationCulprit);
		ReadFloat(TEXT("offscreen_ablation_delta_ms"), OutReport.OffscreenAblationDeltaMs);
		ReadFloat(TEXT("offscreen_cost_fraction"), OutReport.OffscreenCostFraction);

		auto ReadAblationArray = [&Root](const TCHAR* FieldName, TArray<FPerfSubsystemAblationEntry>& Dst)
		{
			const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
			if (!Root->TryGetArrayField(FieldName, Arr) || !Arr)
			{
				return;
			}
			for (const TSharedPtr<FJsonValue>& V : *Arr)
			{
				if (!V.IsValid() || V->Type != EJson::Object)
				{
					continue;
				}
				const TSharedPtr<FJsonObject> Obj = V->AsObject();
				FPerfSubsystemAblationEntry A;
				Obj->TryGetStringField(TEXT("bucket_name"), A.BucketName);
				Obj->TryGetNumberField(TEXT("affected_component_count"), A.AffectedComponentCount);
				double D = 0.0;
				if (Obj->TryGetNumberField(TEXT("baseline_median_frame_ms"), D) && FMath::IsFinite(D)) A.BaselineMedianFrameMs = static_cast<float>(D);
				if (Obj->TryGetNumberField(TEXT("ablated_median_frame_ms"), D) && FMath::IsFinite(D)) A.AblatedMedianFrameMs = static_cast<float>(D);
				if (Obj->TryGetNumberField(TEXT("delta_frame_ms"), D) && FMath::IsFinite(D)) A.DeltaFrameMs = static_cast<float>(D);
				if (Obj->TryGetNumberField(TEXT("delta_gpu_ms"), D) && FMath::IsFinite(D)) A.DeltaGpuMs = static_cast<float>(D);
				if (Obj->TryGetNumberField(TEXT("delta_game_thread_ms"), D) && FMath::IsFinite(D)) A.DeltaGameThreadMs = static_cast<float>(D);
				if (Obj->TryGetNumberField(TEXT("cost_share_pct"), D) && FMath::IsFinite(D)) A.CostSharePct = static_cast<float>(D);
				Dst.Add(MoveTemp(A));
			}
		};
		ReadAblationArray(TEXT("ablation_results"), OutReport.AblationResults);
		ReadAblationArray(TEXT("top_actor_costs"), OutReport.TopActorCosts);

		Root->TryGetStringField(TEXT("gpu_adapter_name"), OutReport.GpuAdapterName);
		ReadInt(TEXT("viewport_width"), OutReport.ViewportResolution.X);
		ReadInt(TEXT("viewport_height"), OutReport.ViewportResolution.Y);
		Root->TryGetStringField(TEXT("map_name"), OutReport.MapName);
		Root->TryGetNumberField(TEXT("camera_x"), OutReport.CameraLocation.X);
		Root->TryGetNumberField(TEXT("camera_y"), OutReport.CameraLocation.Y);
		Root->TryGetNumberField(TEXT("camera_z"), OutReport.CameraLocation.Z);
		Root->TryGetNumberField(TEXT("camera_pitch"), OutReport.CameraRotation.Pitch);
		Root->TryGetNumberField(TEXT("camera_yaw"), OutReport.CameraRotation.Yaw);
		Root->TryGetNumberField(TEXT("camera_roll"), OutReport.CameraRotation.Roll);
		ReadFloat(TEXT("camera_fov_deg"), OutReport.CameraFovDeg);
		ReadFloat(TEXT("screen_percentage"), OutReport.ScreenPercentage);
		Root->TryGetBoolField(TEXT("hwrt_enabled"), OutReport.bHwrtEnabled);
		Root->TryGetStringField(TEXT("scalability_summary"), OutReport.ScalabilitySummary);
		Root->TryGetStringField(TEXT("diagnostic_strip_png_path"), OutReport.DiagnosticStripPngPath);
		return true;
	}

	FPerfOpticsReport RunFramePerformanceDataOptics(
		UWorld* World,
		const FPerfOpticsConfig& Config)
	{
		using namespace PerfOpticsInternal;

		FPerfOpticsReport Report;
		Report.FailureCode = TEXT("NONE");

		if (!IsValid(World))
		{
			Report.bPassed = false;
			Report.FailureCode = TEXT("PERF_INVALID_WORLD");
			AddUniqueFailureCode(Report, TEXT("PERF_INVALID_WORLD"));
			Report.SummaryLog = TEXT("[AgentDataOptics — PerfOptics] Invalid or null UWorld.");
			return Report;
		}

		const TWeakObjectPtr<UWorld> WeakWorld(World);
		const bool bHardwareRhi = (!GUsingNullRHI && GDynamicRHI != nullptr && FApp::CanEverRender());
		Report.bUsedHardwareRhi = bHardwareRhi;

		const int32 WarmupFrames = FMath::Clamp(Config.WarmupFrames, 0, 32);
		const int32 SampleFrames = FMath::Clamp(Config.SampleFrames, 1, 120);
		const int32 StripRes = FMath::Clamp(Config.StripResolution, 256, 768);

		// Scoped background-throttle, VSync, and MaxFPS overrides (priority-safe via FScopedIntCVarOverrides).
		FScopedIntCVarOverrides ScopedPerfCVars(/*bInFlushBeforeAndAfter=*/false);
#if WITH_EDITOR
		bool bSavedThrottleBg = false;
		bool bOverrodeThrottleBg = false;
#endif
		if (Config.bOverrideBackgroundThrottleAndVsync)
		{
			ScopedPerfCVars.OverrideIntIfNotEqual(TEXT("r.VSync"), 0);
			ScopedPerfCVars.OverrideIntIfNotEqual(TEXT("r.VSyncEditor"), 0);
			if (GetCVarFloatOrDefault(TEXT("t.MaxFPS"), 0.0f) > 0.0f)
			{
				ScopedPerfCVars.OverrideFloatIfNotEqual(TEXT("t.MaxFPS"), 0.0f);
			}
#if WITH_EDITOR
			if (UEditorPerformanceSettings* PerfSettings = GetMutableDefault<UEditorPerformanceSettings>())
			{
				bSavedThrottleBg = (PerfSettings->bThrottleCPUWhenNotForeground != 0);
				if (bSavedThrottleBg)
				{
					PerfSettings->bThrottleCPUWhenNotForeground = false;
					bOverrodeThrottleBg = true;
				}
			}
#endif
		}

		ON_SCOPE_EXIT
		{
#if WITH_EDITOR
			if (bOverrodeThrottleBg)
			{
				if (UEditorPerformanceSettings* PerfSettings = GetMutableDefault<UEditorPerformanceSettings>())
				{
					PerfSettings->bThrottleCPUWhenNotForeground = bSavedThrottleBg;
				}
			}
#endif
		};

		// 1. Resolve execution mode, camera, viewport resolution, and environment fingerprint.
		FResolvedCameraAndViewport Ctx = ResolveExecutionContext(World, Config, bHardwareRhi);

		if (World->IsGameWorld() && World->HasBegunPlay() && World->GetTimeSeconds() < 5.0)
		{
			Report.Warnings.Add(FString::Printf(TEXT("The game started only %.1f s ago and may still be filling in. Measure again after it has run for a while."), World->GetTimeSeconds()));
		}

		// Measure at the requested window size, and put the old size back afterwards.
		FViewport* ResizedViewport = nullptr;
		FIntPoint FixedSizeBefore = FIntPoint::ZeroValue;
		if (bHardwareRhi && Config.RequestedResolution.X > 0 && Config.RequestedResolution.Y > 0)
		{
			const FIntPoint Wanted(FMath::Clamp(Config.RequestedResolution.X, 256, 7680), FMath::Clamp(Config.RequestedResolution.Y, 256, 4320));
			FViewport* LiveViewport = Ctx.ResolveLiveViewport();
			if (LiveViewport == nullptr)
			{
				Ctx.ViewportResolution = Wanted;
			}
			else
			{
				if (LiveViewport->IsSlateViewport())
				{
					FSceneViewport* SceneViewport = static_cast<FSceneViewport*>(LiveViewport);
					FixedSizeBefore = SceneViewport->HasFixedSize() ? SceneViewport->GetSizeXY() : FIntPoint::ZeroValue;
					ResizedViewport = LiveViewport;
					SceneViewport->SetFixedViewportSize(Wanted.X, Wanted.Y);
					FlushRenderingCommands();
				}
				Ctx.ViewportResolution = LiveViewport->GetSizeXY();
			}
			if (Ctx.ViewportResolution != Config.RequestedResolution)
			{
				Report.Warnings.Add(FString::Printf(TEXT("Asked for a %dx%d window but measured at %dx%d."),
					Config.RequestedResolution.X, Config.RequestedResolution.Y, Ctx.ViewportResolution.X, Ctx.ViewportResolution.Y));
			}
		}
		ON_SCOPE_EXIT
		{
			// Only if it is still the same live viewport: PIE may have ended while measuring.
			if (ResizedViewport != nullptr && Ctx.ResolveLiveViewport(/*bAllowEmpty=*/true) == ResizedViewport)
			{
				static_cast<FSceneViewport*>(ResizedViewport)->SetFixedViewportSize(FixedSizeBefore.X, FixedSizeBefore.Y);
			}
		};

#if WITH_EDITOR
		// If caller explicitly supplied a camera while profiling an EditorViewport, temporarily position the
		// Editor viewport camera so timed frames, ProfileGPU, draw calls, and the 4-panel strip all measure the same view.
		bool bRestoredEditorCam = false;
		FVector SavedEditorCamLoc = FVector::ZeroVector;
		FRotator SavedEditorCamRot = FRotator::ZeroRotator;
		float SavedEditorCamFov = 90.0f;
		if (Config.bHasExplicitCamera && Ctx.EditorViewportClient != nullptr && GEditor != nullptr &&
			GEditor->GetLevelViewportClients().Contains(Ctx.EditorViewportClient))
		{
			SavedEditorCamLoc = Ctx.EditorViewportClient->GetViewLocation();
			SavedEditorCamRot = Ctx.EditorViewportClient->GetViewRotation();
			SavedEditorCamFov = Ctx.EditorViewportClient->ViewFOV;
			Ctx.EditorViewportClient->SetViewLocation(Ctx.CamLoc);
			Ctx.EditorViewportClient->SetViewRotation(Ctx.CamRot);
			Ctx.EditorViewportClient->ViewFOV = Ctx.FovDeg;
			bRestoredEditorCam = true;
		}
		ON_SCOPE_EXIT
		{
			if (bRestoredEditorCam && Ctx.EditorViewportClient != nullptr && GEditor != nullptr &&
				GEditor->GetLevelViewportClients().Contains(Ctx.EditorViewportClient))
			{
				Ctx.EditorViewportClient->SetViewLocation(SavedEditorCamLoc);
				Ctx.EditorViewportClient->SetViewRotation(SavedEditorCamRot);
				Ctx.EditorViewportClient->ViewFOV = SavedEditorCamFov;
			}
		};
#endif

		Report.ExecutionMode = Ctx.ExecutionMode;
		Report.ViewportResolution = Ctx.ViewportResolution;
		Report.MapName = UWorld::RemovePIEPrefix(World->GetOutermost()->GetName());
		Report.CameraLocation = Ctx.CamLoc;
		Report.CameraRotation = Ctx.CamRot;
		Report.CameraFovDeg = Ctx.FovDeg;
		Report.GpuAdapterName = bHardwareRhi ? FString(GRHIAdapterName) : TEXT("NullRHI");
		if (Report.GpuAdapterName.IsEmpty())
		{
			Report.GpuAdapterName = (GDynamicRHI != nullptr) ? FString(GDynamicRHI->GetName()) : TEXT("UnknownRHI");
		}
		Report.ScreenPercentage = GetCVarFloatOrDefault(TEXT("r.ScreenPercentage"), 100.0f);
		if (Report.ScreenPercentage <= 0.0f)
		{
			Report.ScreenPercentage = GetCVarFloatOrDefault(TEXT("r.ScreenPercentage.Default"), 100.0f);
		}
		const bool bRayTracingEnabled =
			(GetCVarIntOrDefault(TEXT("r.RayTracing"), 0) != 0) &&
			(GetCVarIntOrDefault(TEXT("r.RayTracing.Enable"), 1) != 0);
		Report.bHwrtEnabled = bRayTracingEnabled && (GetCVarIntOrDefault(TEXT("r.Lumen.HardwareRayTracing"), 1) != 0);
		Report.ScalabilitySummary = FString::Printf(
			TEXT("VD=%d Shd=%d GI=%d Refl=%d PP=%d Fx=%d AA=%d ShdQ=%d Tex=%d Pool=%.0fMB"),
			GetCVarIntOrDefault(TEXT("sg.ViewDistanceQuality"), 3),
			GetCVarIntOrDefault(TEXT("sg.ShadowQuality"), 3),
			GetCVarIntOrDefault(TEXT("sg.GlobalIlluminationQuality"), 3),
			GetCVarIntOrDefault(TEXT("sg.ReflectionQuality"), 3),
			GetCVarIntOrDefault(TEXT("sg.PostProcessQuality"), 3),
			GetCVarIntOrDefault(TEXT("sg.EffectsQuality"), 3),
			GetCVarIntOrDefault(TEXT("sg.AntiAliasingQuality"), 3),
			GetCVarIntOrDefault(TEXT("sg.ShadingQuality"), 3),
			GetCVarIntOrDefault(TEXT("sg.TextureQuality"), 3),
			GetCVarFloatOrDefault(TEXT("r.Streaming.PoolSize"), 0.0f));

		// 2. Build camera frustum and collect active + out-of-frustum scene work inventory.
		const float AspectRatio = (Ctx.ViewportResolution.Y > 0)
			? (static_cast<float>(Ctx.ViewportResolution.X) / static_cast<float>(Ctx.ViewportResolution.Y))
			: (16.0f / 9.0f);
		const FConvexVolume CameraFrustum = BuildCameraFrustum(Ctx.CamLoc, Ctx.CamRot, Ctx.FovDeg, AspectRatio);
		const FSceneActiveInventory Inventory = CollectSceneActiveInventory(World, CameraFrustum, Ctx.bIsPieWorld);

		Report.TotalVisibleMeshComponents = Inventory.TotalVisibleMeshComponents;
		Report.ActiveMeshDeformerCount = Inventory.ActiveMeshDeformerCount;
		Report.ActiveMeshDeformerVertices = Inventory.ActiveMeshDeformerVertices;
		Report.OffscreenActiveDeformerCount = Inventory.OffscreenActiveDeformerCount;
		Report.OffscreenActiveDeformerVertices = Inventory.OffscreenActiveDeformerVertices;
		Report.OffscreenActiveClothCount = Inventory.OffscreenActiveClothCount;
		Report.OffscreenActiveGroomCount = Inventory.OffscreenActiveGroomCount;
		Report.OffscreenActiveVfxCount = Inventory.OffscreenActiveVfxCount;
		Report.OffscreenActiveShadowLightCount = Inventory.OffscreenActiveShadowLightCount;
		Report.OffscreenActiveActorNames = Inventory.OffscreenActiveActorNames;
		Report.HiddenSimulatingClothCount = Inventory.HiddenSimulatingClothCount;
		Report.HiddenSimulatingActorNames = Inventory.HiddenSimulatingActorNames;
		Report.ActiveTickingComponentCount = Inventory.ActiveTickingComponentCount;
		Report.TopTickingActorSummary = Inventory.TopTickingActorSummary;
		if (GEngine && GEngine->ViewExtensions.IsValid() && World->Scene != nullptr)
		{
			FSceneViewExtensionContext ViewExtCtx(World->Scene);
			Report.ActiveSceneViewExtensionCount = GEngine->ViewExtensions->GatherActiveExtensions(ViewExtCtx).Num();
		}

		// 3. Create transient headless SceneCapture2D when running without an interactive viewport (e.g. -RenderOffscreen).
		TStrongObjectPtr<UTextureRenderTarget2D> HeadlessRT;
		TStrongObjectPtr<USceneCaptureComponent2D> HeadlessCaptureComp;
		if (bHardwareRhi && Ctx.ResolveLiveViewport() == nullptr && World->Scene != nullptr)
		{
			HeadlessRT.Reset(NewObject<UTextureRenderTarget2D>(GetTransientPackage(), NAME_None, RF_Transient));
			HeadlessRT->RenderTargetFormat = ETextureRenderTargetFormat::RTF_RGBA16f;
			HeadlessRT->ClearColor = FLinearColor::Black;
			HeadlessRT->bAutoGenerateMips = false;
			HeadlessRT->InitAutoFormat(FMath::Clamp(Ctx.ViewportResolution.X, 256, 7680), FMath::Clamp(Ctx.ViewportResolution.Y, 256, 4320));
			HeadlessRT->UpdateResourceImmediate(true);

			HeadlessCaptureComp.Reset(NewObject<USceneCaptureComponent2D>(World, NAME_None, RF_Transient));
			HeadlessCaptureComp->ProjectionType = ECameraProjectionMode::Perspective;
			HeadlessCaptureComp->FOVAngle = Ctx.FovDeg;
			HeadlessCaptureComp->CaptureSource = ESceneCaptureSource::SCS_FinalToneCurveHDR;
			HeadlessCaptureComp->bCaptureEveryFrame = false;
			HeadlessCaptureComp->bCaptureOnMovement = false;
			HeadlessCaptureComp->bAlwaysPersistRenderingState = true;
			HeadlessCaptureComp->bUseRayTracingIfEnabled = bRayTracingEnabled;
			HeadlessCaptureComp->TextureTarget = HeadlessRT.Get();
			HeadlessCaptureComp->ShowFlags = FEngineShowFlags(ESFIM_Game);
			ApplyViewMode(VMI_Lit, /*bPerspective=*/true, HeadlessCaptureComp->ShowFlags);
			HeadlessCaptureComp->ShowFlags.SetMotionBlur(false);
			HeadlessCaptureComp->PostProcessBlendWeight = 1.0f;
			HeadlessCaptureComp->PostProcessSettings.bOverride_DynamicGlobalIlluminationMethod = true;
			HeadlessCaptureComp->PostProcessSettings.DynamicGlobalIlluminationMethod =
				static_cast<EDynamicGlobalIlluminationMethod::Type>(FMath::Clamp(GetCVarIntOrDefault(TEXT("r.DynamicGlobalIlluminationMethod"), 1), 0, 3));
			HeadlessCaptureComp->PostProcessSettings.bOverride_ReflectionMethod = true;
			HeadlessCaptureComp->PostProcessSettings.ReflectionMethod =
				static_cast<EReflectionMethod::Type>(FMath::Clamp(GetCVarIntOrDefault(TEXT("r.ReflectionMethod"), 1), 0, 2));
			HeadlessCaptureComp->RegisterComponentWithWorld(World);
			HeadlessCaptureComp->SetWorldLocationAndRotation(Ctx.CamLoc, Ctx.CamRot);
		}

		// Mirror FViewport::HighResScreenshot() (UnrealClient.cpp:1692): inside a live Editor tick
		// (!IsRunningCommandlet()), FEngineLoop::Tick already broadcast OnBeginFrameRT and expects a matching
		// open frame on return. Close the enclosing RT frame before our sub-frame loop and re-open it on exit.
		const bool bBracketOuterEngineLoopFrame = bHardwareRhi && !IsRunningCommandlet();
		if (bBracketOuterEngineLoopFrame)
		{
			ENQUEUE_RENDER_COMMAND(ADOPerfCloseEnclosingFrame)(
				[](FRHICommandListImmediate& RHICmdList)
				{
					FCoreDelegates::OnEndFrameRT.Broadcast();
					RHICmdList.EndFrame();
				});
			FlushRenderingCommands();
		}

		ON_SCOPE_EXIT
		{
			if (HeadlessCaptureComp.IsValid())
			{
				HeadlessCaptureComp->TextureTarget = nullptr;
				HeadlessCaptureComp->DestroyComponent();
			}
			if (HeadlessRT.IsValid())
			{
				HeadlessRT->ReleaseResource();
			}
			if (bBracketOuterEngineLoopFrame)
			{
				++GFrameCounter;
				const uint64 ReopenCounter = GFrameCounter;
				ENQUEUE_RENDER_COMMAND(ADOPerfReopenEnclosingFrame)(
					[ReopenCounter](FRHICommandListImmediate& RHICmdList)
					{
						GFrameCounterRenderThread = ReopenCounter;
						++GFrameNumberRenderThread;
						FCoreDelegates::OnBeginFrameRT.Broadcast();
					});
			}
			if (bHardwareRhi)
			{
				FlushRenderingCommands();
			}
		};

		// 4. Warmup + measured frame timing batch.
		const FFrameTimingBatch BaseBatch = RunTimingBatch(
			WeakWorld, Ctx, HeadlessCaptureComp.Get(), bHardwareRhi, WarmupFrames, SampleFrames);
		if (BaseBatch.bWorldInvalidated || !WeakWorld.IsValid() || BaseBatch.FrameMs.Num() == 0)
		{
			Report.bPassed = false;
			AddUniqueFailureCode(Report, TEXT("PERF_INVALID_WORLD"));
			Report.FailureCode = TEXT("PERF_INVALID_WORLD");
			Report.SummaryLog = TEXT("[AgentDataOptics — PerfOptics] Aborted: profiled world was destroyed or invalidated during frame sampling (e.g. PIE ended or map changed).");
			return Report;
		}

		Report.SampledFrameCount = BaseBatch.FrameMs.Num();
		Report.MedianFrameMs = ComputePercentile(BaseBatch.FrameMs, 0.50f);
		Report.MeanFrameMs = ComputeMean(BaseBatch.FrameMs);
		Report.P90FrameMs = ComputePercentile(BaseBatch.FrameMs, 0.90f);
		Report.P99FrameMs = ComputePercentile(BaseBatch.FrameMs, 0.99f);
		Report.MaxFrameMs = ComputePercentile(BaseBatch.FrameMs, 1.00f);
		Report.MedianFps = (Report.MedianFrameMs > 1.0e-3f) ? (1000.0f / Report.MedianFrameMs) : 0.0f;
		Report.HitchRatio = (Report.MedianFrameMs > 0.05f) ? (Report.P99FrameMs / Report.MedianFrameMs) : 1.0f;

		Report.MedianGameThreadMs = ComputePercentile(BaseBatch.GameThreadMs, 0.50f);
		Report.MedianStepMs = ComputePercentile(BaseBatch.StepMs, 0.50f);
		Report.MedianRenderThreadMs = ComputePercentile(BaseBatch.RenderThreadMs, 0.50f);
		Report.MedianRhiThreadMs = ComputePercentile(BaseBatch.RhiThreadMs, 0.50f);
		Report.MedianGpuMs = ComputePercentile(BaseBatch.GpuMs, 0.50f);
		Report.GpuTimeSource = BaseBatch.GpuTimeSource;
		Report.DrawCalls = BaseBatch.LastDrawCalls;
		Report.Primitives = BaseBatch.LastPrimitives;

		// 5. Hierarchical UE 5.9 ProfileGPU JSON capture (inclusive + exclusive self-time + dispatch counts).
#if WITH_PROFILEGPU
		if (bHardwareRhi && WeakWorld.IsValid())
		{
			FString ProfileGpuJson;
			if (CaptureProfileGpuJsonForOneFrame(WeakWorld, Ctx, HeadlessCaptureComp.Get(), ProfileGpuJson))
			{
				if (ParseProfileGpuJsonTree(ProfileGpuJson, Report.TotalProfiledGpuMs, Report.TopPasses, /*MaxTopPasses=*/64, &Report.TruncatedPassFloorMs))
				{
					if (Report.MedianGpuMs <= 0.001f && Report.TotalProfiledGpuMs > 0.0f)
					{
						Report.MedianGpuMs = Report.TotalProfiledGpuMs;
						Report.GpuTimeSource = TEXT("ProfiledFrame");
						Report.MedianFrameMs = FMath::Max(Report.MedianFrameMs, Report.MedianGpuMs);
						Report.P90FrameMs = FMath::Max(Report.P90FrameMs, Report.MedianFrameMs);
						Report.P99FrameMs = FMath::Max(Report.P99FrameMs, Report.P90FrameMs);
						Report.MaxFrameMs = FMath::Max(Report.MaxFrameMs, Report.P99FrameMs);
						Report.MedianFps = (Report.MedianFrameMs > 1.0e-3f) ? (1000.0f / Report.MedianFrameMs) : 0.0f;
						Report.HitchRatio = (Report.MedianFrameMs > 0.05f) ? (Report.P99FrameMs / Report.MedianFrameMs) : 1.0f;
					}
					if (Report.TopPasses.Num() > 0)
					{
						Report.TopSelfPassName = Report.TopPasses[0].EventName;
						Report.TopSelfPassFullPath = Report.TopPasses[0].FullPath;
						Report.TopSelfPassMs = Report.TopPasses[0].ExclusiveSelfMs;
						Report.TopSelfPassDominancePct = Report.TopPasses[0].ShareOfGpuPct;
						for (const FPerfGpuPassEntry& P : Report.TopPasses)
						{
							if (P.DispatchCount > Report.MaxPassDispatchesPerFrame)
							{
								Report.MaxPassDispatchesPerFrame = P.DispatchCount;
								Report.MostDispatchedPassName = P.EventName;
							}
						}
					}
				}
			}
			if (!WeakWorld.IsValid())
			{
				Report.bPassed = false;
				AddUniqueFailureCode(Report, TEXT("PERF_INVALID_WORLD"));
				Report.FailureCode = TEXT("PERF_INVALID_WORLD");
				Report.SummaryLog = TEXT("[AgentDataOptics — PerfOptics] Aborted: profiled world was destroyed or invalidated during ProfileGPU capture.");
				return Report;
			}
			// Re-read draw/primitive counts after ProfileGPU EOP completion in case they populated on the profiled frame.
			if (Report.DrawCalls == 0 && GNumDrawCallsRHI[0] > 0)
			{
				Report.DrawCalls = GNumDrawCallsRHI[0];
			}
			if (Report.Primitives == 0 && GNumPrimitivesDrawnRHI[0] > 0)
			{
				Report.Primitives = GNumPrimitivesDrawnRHI[0];
			}
		}
#endif // WITH_PROFILEGPU
		if (bHardwareRhi && Report.GpuTimeSource != TEXT("PerFrame"))
		{
			Report.Warnings.Add(Report.GpuTimeSource == TEXT("None")
				? TEXT("No GPU time was available, so frame times cover the CPU only.")
				: Report.GpuTimeSource == TEXT("ProfiledFrame")
				? TEXT("GPU time comes from one profiled frame, not measured per frame. Treat it as approximate.")
				: TEXT("GPU time is one reading from the last-frame counter, not measured per frame. Treat it as approximate."));
		}

		// Classify primary bottleneck thread.
		{
			const float MaxT = FMath::Max(
				FMath::Max(Report.MedianGameThreadMs, Report.MedianRenderThreadMs),
				FMath::Max(Report.MedianRhiThreadMs, Report.MedianGpuMs));
			if (MaxT <= 0.01f)
			{
				Report.PrimaryBottleneckThread = TEXT("Balanced");
			}
			else if (Report.MedianGpuMs >= MaxT * 0.95f && Report.MedianGpuMs >= Report.MedianGameThreadMs)
			{
				Report.PrimaryBottleneckThread = TEXT("GPU");
			}
			else if (Report.MedianGameThreadMs >= MaxT * 0.95f)
			{
				Report.PrimaryBottleneckThread = TEXT("GameThread");
			}
			else if (Report.MedianRenderThreadMs >= MaxT * 0.95f)
			{
				Report.PrimaryBottleneckThread = TEXT("RenderThread");
			}
			else if (Report.MedianRhiThreadMs >= MaxT * 0.95f)
			{
				Report.PrimaryBottleneckThread = TEXT("RHIThread");
			}
			else
			{
				Report.PrimaryBottleneckThread = TEXT("Balanced");
			}
		}

		// 6. VRAM, Texture Streaming Pool, and PSO precompile backlog.
		if (bHardwareRhi && GDynamicRHI != nullptr)
		{
			FRHIMemoryStats MemStats;
			RHIGetMemoryStats(MemStats);
			constexpr double BytesToMb = 1.0 / (1024.0 * 1024.0);
			if (MemStats.IsValid())
			{
				Report.VramUsedMb = static_cast<float>(static_cast<double>(MemStats.UsedLocal) * BytesToMb);
				Report.VramBudgetMb = static_cast<float>(static_cast<double>(MemStats.BudgetLocal) * BytesToMb);
			}
			else
			{
				FTextureMemoryStats TexMem;
				RHIGetTextureMemoryStats(TexMem);
				if (TexMem.AreHardwareStatsValid())
				{
					Report.VramUsedMb = static_cast<float>(static_cast<double>(TexMem.StreamingMemorySize + TexMem.NonStreamingMemorySize) * BytesToMb);
					Report.VramBudgetMb = static_cast<float>(static_cast<double>(TexMem.GetTotalDeviceWorkingMemory()) * BytesToMb);
				}
			}
		}
		QueryTextureStreamingPoolStatsMb(
			Report.TextureStreamingPoolBudgetMb,
			Report.TextureStreamingRequiredMb,
			Report.TextureStreamingOverBudgetMb);
		Report.PsoPrecompilesRemaining = static_cast<int32>(FShaderPipelineCache::NumPrecompilesRemaining());

		// 7. Shader Complexity & Quad Overdraw GPU heatmaps (and Beauty panel for the 4-panel strip).
		TArray<FColor> BeautyPanel;
		TArray<FColor> ShaderPanel;
		TArray<FColor> QuadPanel;
		bool bDebugShadersStillCompiling = false;
		CaptureBeautyAndDebugHeatmaps(
			WeakWorld.Get(),
			Ctx,
			StripRes,
			bHardwareRhi,
			BeautyPanel,
			ShaderPanel,
			QuadPanel,
			Report.ShaderComplexityMeanNormalized,
			Report.ShaderComplexityHotspotFraction,
			Report.QuadOverdrawMean,
			Report.QuadOverdrawHotspotFraction,
			Report.bShaderComplexityMeasured,
			Report.bQuadOverdrawMeasured,
			bDebugShadersStillCompiling);
		if (bDebugShadersStillCompiling)
		{
			Report.Warnings.Add(TEXT("Shaders were still compiling after 30 s. Objects without theirs are left out of shader complexity and overdraw, so both may read too low."));
		}
		if (bHardwareRhi && (!Report.bShaderComplexityMeasured || !Report.bQuadOverdrawMeasured))
		{
			Report.Warnings.Add(FString::Printf(
				TEXT("%s came back empty: treat it as unknown, not 0. Either nothing solid is in view, or the debug view's shaders were not ready."),
				Report.bQuadOverdrawMeasured ? TEXT("Shader complexity")
					: Report.bShaderComplexityMeasured ? TEXT("Quad overdraw") : TEXT("Shader complexity and quad overdraw")));
		}

		// 8. Opt-in reversible subsystem & actor ablation (every toggled component is restored via ON_SCOPE_EXIT).
		bool bAblationWorldInvalidated = false;
		if (Config.bRunSubsystemAblation && WeakWorld.IsValid())
		{
			Report.bRanSubsystemAblation = true;
			const int32 AblWarmup = FMath::Clamp(WarmupFrames / 2, 1, 4);
			const int32 AblSamples = FMath::Clamp(SampleFrames / 2, 3, 12);

			// 8a. OutOfFrustumActors bucket (offscreen deformers/cloth/grooms/VFX + offscreen shadow lights).
			const int32 OffscreenCount = Inventory.OutOfFrustumPrimitives.Num() + Inventory.OutOfFrustumShadowLights.Num();
			if (OffscreenCount > 0 && !bAblationWorldInvalidated && WeakWorld.IsValid())
			{
				TArray<FSavedPrimitiveState> SavedPrims;
				TArray<FSavedLightState> SavedLights;
				const FPerfSubsystemAblationEntry E = RunAblationBucket(
					TEXT("OutOfFrustumActors"),
					OffscreenCount,
					Report.MedianFrameMs,
					Report.MedianGpuMs,
					Report.MedianGameThreadMs,
					WeakWorld,
					Ctx,
					HeadlessCaptureComp.Get(),
					bHardwareRhi,
					AblWarmup,
					AblSamples,
					[&]()
					{
						for (const TWeakObjectPtr<UPrimitiveComponent>& WeakP : Inventory.OutOfFrustumPrimitives)
						{
							if (UPrimitiveComponent* P = WeakP.Get())
							{
								FSavedPrimitiveState S;
								S.Comp = WeakP;
								S.bWasVisible = P->IsVisible();
								S.bWasTickEnabled = P->IsComponentTickEnabled();
								if (IsNiagaraComponentByClassName(P))
								{
									if (InvokeZeroArgBoolUFunction(P, TEXT("IsPaused"), S.bWasNiagaraPaused))
									{
										InvokeOneBoolArgVoidUFunction(P, TEXT("SetPaused"), true);
										S.bTouchedNiagaraPause = true;
									}
								}
								if (IsChaosClothComponent(P))
								{
									if (InvokeZeroArgBoolUFunction(P, TEXT("IsSimulationSuspended"), S.bWasChaosClothSuspended))
									{
										InvokeZeroArgVoidUFunction(P, TEXT("SuspendSimulation"));
										S.bTouchedChaosClothSuspend = true;
									}
								}
								SavedPrims.Add(S);
								P->SetVisibility(false, /*bPropagateToChildren=*/false);
								P->SetComponentTickEnabled(false);
							}
						}
						for (const TWeakObjectPtr<ULightComponent>& WeakL : Inventory.OutOfFrustumShadowLights)
						{
							if (ULightComponent* L = WeakL.Get())
							{
								SavedLights.Add({ WeakL, L->IsVisible(), static_cast<bool>(L->CastShadows) });
								L->SetCastShadows(false);
							}
						}
					},
					[&]()
					{
						for (const FSavedPrimitiveState& S : SavedPrims)
						{
							if (UPrimitiveComponent* P = S.Comp.Get())
							{
								P->SetVisibility(S.bWasVisible, /*bPropagateToChildren=*/false);
								P->SetComponentTickEnabled(S.bWasTickEnabled);
								if (S.bTouchedNiagaraPause)
								{
									InvokeOneBoolArgVoidUFunction(P, TEXT("SetPaused"), S.bWasNiagaraPaused);
								}
								if (S.bTouchedChaosClothSuspend && !S.bWasChaosClothSuspended)
								{
									InvokeZeroArgVoidUFunction(P, TEXT("ResumeSimulation"));
								}
							}
						}
						for (const FSavedLightState& S : SavedLights)
						{
							if (ULightComponent* L = S.Light.Get())
							{
								L->SetCastShadows(S.bWasCastShadows);
							}
						}
					},
					&bAblationWorldInvalidated);
				if (!bAblationWorldInvalidated)
				{
					Report.OffscreenAblationDeltaMs = FMath::Max(0.0f, E.DeltaFrameMs);
					Report.OffscreenCostFraction = (Report.MedianFrameMs > 0.01f)
						? FMath::Clamp(Report.OffscreenAblationDeltaMs / Report.MedianFrameMs, 0.0f, 1.0f)
						: 0.0f;
					Report.AblationResults.Add(E);
				}
			}

			// 8b. MeshDeformers bucket (preserves the ORIGINAL MeshDeformerInstanceSettings object & bSetMeshDeformer flag intact!).
			if (Inventory.MeshDeformerComponents.Num() > 0 && !bAblationWorldInvalidated && WeakWorld.IsValid())
			{
				const FBoolProperty* SetDeformerProp = FindFProperty<FBoolProperty>(USkinnedMeshComponent::StaticClass(), TEXT("bSetMeshDeformer"));
				const FBoolProperty* AlwaysUseProp = FindFProperty<FBoolProperty>(USkinnedMeshComponent::StaticClass(), TEXT("bAlwaysUseMeshDeformer"));
				const FObjectPropertyBase* DeformerObjProp = FindFProperty<FObjectPropertyBase>(USkinnedMeshComponent::StaticClass(), TEXT("MeshDeformer"));
				const FObjectPropertyBase* SettingsObjProp = FindFProperty<FObjectPropertyBase>(USkinnedMeshComponent::StaticClass(), TEXT("MeshDeformerInstanceSettings"));

				TArray<FSavedDeformerState> SavedDefs;
				const FPerfSubsystemAblationEntry E = RunAblationBucket(
					TEXT("MeshDeformers"),
					Inventory.MeshDeformerComponents.Num(),
					Report.MedianFrameMs,
					Report.MedianGpuMs,
					Report.MedianGameThreadMs,
					WeakWorld,
					Ctx,
					HeadlessCaptureComp.Get(),
					bHardwareRhi,
					AblWarmup,
					AblSamples,
					[&]()
					{
						for (const TWeakObjectPtr<USkinnedMeshComponent>& WeakSk : Inventory.MeshDeformerComponents)
						{
							if (USkinnedMeshComponent* Sk = WeakSk.Get())
							{
								FSavedDeformerState S;
								S.Comp = WeakSk;
								S.SavedDeformer = Sk->GetComponentMeshDeformer();
								S.bSavedSetMeshDeformer = SetDeformerProp ? SetDeformerProp->GetPropertyValue_InContainer(Sk) : S.SavedDeformer.IsValid();
								S.bSavedAlwaysUseMeshDeformer = AlwaysUseProp ? AlwaysUseProp->GetPropertyValue_InContainer(Sk) : Sk->GetAlwaysUseMeshDeformer();
								S.SavedOriginalSettings.Reset(Sk->GetMeshDeformerInstanceSettings());
								SavedDefs.Add(MoveTemp(S));

								if (AlwaysUseProp)
								{
									AlwaysUseProp->SetPropertyValue_InContainer(Sk, false);
								}
								Sk->SetMeshDeformer(nullptr);
							}
						}
					},
					[&]()
					{
						for (const FSavedDeformerState& S : SavedDefs)
						{
							if (USkinnedMeshComponent* Sk = S.Comp.Get())
							{
								if (SetDeformerProp && AlwaysUseProp && DeformerObjProp && SettingsObjProp)
								{
									AlwaysUseProp->SetPropertyValue_InContainer(Sk, S.bSavedAlwaysUseMeshDeformer);
									SetDeformerProp->SetPropertyValue_InContainer(Sk, S.bSavedSetMeshDeformer);
									DeformerObjProp->SetObjectPropertyValue_InContainer(Sk, S.SavedDeformer.Get());
									// Restore the exact original settings UObject BEFORE ReregisterComponent() -> OnRegister()
									// calls CreateMeshDeformerInstances(GetActiveMeshDeformers()) without recreating settings!
									SettingsObjProp->SetObjectPropertyValue_InContainer(Sk, S.SavedOriginalSettings.Get());
									if (Sk->IsRegistered())
									{
										Sk->ReregisterComponent();
									}
									else
									{
										Sk->MarkRenderStateDirty();
									}
								}
								else
								{
									Sk->SetAlwaysUseMeshDeformer(S.bSavedAlwaysUseMeshDeformer);
									if (S.bSavedSetMeshDeformer)
									{
										Sk->SetMeshDeformer(S.SavedDeformer.Get());
									}
									else
									{
										Sk->UnsetMeshDeformer();
									}
								}
							}
						}
					},
					&bAblationWorldInvalidated);
				if (!bAblationWorldInvalidated)
				{
					Report.AblationResults.Add(E);
				}
			}

			// 8c. ChaosCloth bucket (suspends both USkeletalMeshComponent cloth and UChaosClothComponent simulation + tick).
			if (Inventory.ClothComponents.Num() > 0 && !bAblationWorldInvalidated && WeakWorld.IsValid())
			{
				TArray<FSavedClothState> SavedCloths;
				const FPerfSubsystemAblationEntry E = RunAblationBucket(
					TEXT("ChaosCloth"),
					Inventory.ClothComponents.Num(),
					Report.MedianFrameMs,
					Report.MedianGpuMs,
					Report.MedianGameThreadMs,
					WeakWorld,
					Ctx,
					HeadlessCaptureComp.Get(),
					bHardwareRhi,
					AblWarmup,
					AblSamples,
					[&]()
					{
						for (const TWeakObjectPtr<UPrimitiveComponent>& WeakP : Inventory.ClothComponents)
						{
							if (UPrimitiveComponent* P = WeakP.Get())
							{
								FSavedClothState S;
								S.Comp = WeakP;
								S.bWasVisible = P->IsVisible();
								S.bWasTickEnabled = P->IsComponentTickEnabled();
								if (USkeletalMeshComponent* Skel = Cast<USkeletalMeshComponent>(P))
								{
									S.bIsSkelMesh = true;
									S.bWasSuspended = Skel->IsClothingSimulationSuspended();
									Skel->SuspendClothingSimulation();
								}
								else
								{
									InvokeZeroArgBoolUFunction(P, TEXT("IsSimulationSuspended"), S.bWasSuspended);
									InvokeZeroArgVoidUFunction(P, TEXT("SuspendSimulation"));
									P->SetComponentTickEnabled(false);
									P->SetVisibility(false, /*bPropagateToChildren=*/false);
								}
								SavedCloths.Add(S);
							}
						}
					},
					[&]()
					{
						for (const FSavedClothState& S : SavedCloths)
						{
							if (UPrimitiveComponent* P = S.Comp.Get())
							{
								if (S.bIsSkelMesh)
								{
									if (USkeletalMeshComponent* Skel = Cast<USkeletalMeshComponent>(P))
									{
										if (!S.bWasSuspended)
										{
											Skel->ResumeClothingSimulation();
										}
									}
								}
								else
								{
									if (!S.bWasSuspended)
									{
										InvokeZeroArgVoidUFunction(P, TEXT("ResumeSimulation"));
									}
									P->SetComponentTickEnabled(S.bWasTickEnabled);
									P->SetVisibility(S.bWasVisible, /*bPropagateToChildren=*/false);
								}
							}
						}
					},
					&bAblationWorldInvalidated);
				if (!bAblationWorldInvalidated)
				{
					Report.AblationResults.Add(E);
				}
			}

			// 8d. Grooms bucket.
			if (Inventory.GroomComponents.Num() > 0 && !bAblationWorldInvalidated && WeakWorld.IsValid())
			{
				TArray<FSavedPrimitiveState> SavedGrooms;
				const FPerfSubsystemAblationEntry E = RunAblationBucket(
					TEXT("Grooms"),
					Inventory.GroomComponents.Num(),
					Report.MedianFrameMs,
					Report.MedianGpuMs,
					Report.MedianGameThreadMs,
					WeakWorld,
					Ctx,
					HeadlessCaptureComp.Get(),
					bHardwareRhi,
					AblWarmup,
					AblSamples,
					[&]()
					{
						for (const TWeakObjectPtr<UPrimitiveComponent>& WeakP : Inventory.GroomComponents)
						{
							if (UPrimitiveComponent* P = WeakP.Get())
							{
								FSavedPrimitiveState S;
								S.Comp = WeakP;
								S.bWasVisible = P->IsVisible();
								S.bWasTickEnabled = P->IsComponentTickEnabled();
								SavedGrooms.Add(S);
								P->SetVisibility(false, /*bPropagateToChildren=*/false);
								P->SetComponentTickEnabled(false);
							}
						}
					},
					[&]()
					{
						for (const FSavedPrimitiveState& S : SavedGrooms)
						{
							if (UPrimitiveComponent* P = S.Comp.Get())
							{
								P->SetVisibility(S.bWasVisible, /*bPropagateToChildren=*/false);
								P->SetComponentTickEnabled(S.bWasTickEnabled);
							}
						}
					},
					&bAblationWorldInvalidated);
				if (!bAblationWorldInvalidated)
				{
					Report.AblationResults.Add(E);
				}
			}

			// 8e. NiagaraVfx bucket (pauses FNiagaraWorldManager simulation via SetPaused UFUNCTION + hides visibility).
			if (Inventory.NiagaraComponents.Num() > 0 && !bAblationWorldInvalidated && WeakWorld.IsValid())
			{
				TArray<FSavedPrimitiveState> SavedVfx;
				const FPerfSubsystemAblationEntry E = RunAblationBucket(
					TEXT("NiagaraVfx"),
					Inventory.NiagaraComponents.Num(),
					Report.MedianFrameMs,
					Report.MedianGpuMs,
					Report.MedianGameThreadMs,
					WeakWorld,
					Ctx,
					HeadlessCaptureComp.Get(),
					bHardwareRhi,
					AblWarmup,
					AblSamples,
					[&]()
					{
						for (const TWeakObjectPtr<UPrimitiveComponent>& WeakP : Inventory.NiagaraComponents)
						{
							if (UPrimitiveComponent* P = WeakP.Get())
							{
								FSavedPrimitiveState S;
								S.Comp = WeakP;
								S.bWasVisible = P->IsVisible();
								S.bWasTickEnabled = P->IsComponentTickEnabled();
								if (InvokeZeroArgBoolUFunction(P, TEXT("IsPaused"), S.bWasNiagaraPaused))
								{
									InvokeOneBoolArgVoidUFunction(P, TEXT("SetPaused"), true);
									S.bTouchedNiagaraPause = true;
								}
								SavedVfx.Add(S);
								P->SetVisibility(false, /*bPropagateToChildren=*/false);
								P->SetComponentTickEnabled(false);
							}
						}
					},
					[&]()
					{
						for (const FSavedPrimitiveState& S : SavedVfx)
						{
							if (UPrimitiveComponent* P = S.Comp.Get())
							{
								P->SetVisibility(S.bWasVisible, /*bPropagateToChildren=*/false);
								P->SetComponentTickEnabled(S.bWasTickEnabled);
								if (S.bTouchedNiagaraPause)
								{
									InvokeOneBoolArgVoidUFunction(P, TEXT("SetPaused"), S.bWasNiagaraPaused);
								}
							}
						}
					},
					&bAblationWorldInvalidated);
				if (!bAblationWorldInvalidated)
				{
					Report.AblationResults.Add(E);
				}
			}

			// 8f. DynamicLights bucket (disables dynamic shadow casting across movable/stationary shadow-casting lights).
			if (Inventory.DynamicShadowLightComponents.Num() > 0 && !bAblationWorldInvalidated && WeakWorld.IsValid())
			{
				TArray<FSavedLightState> SavedLights;
				const FPerfSubsystemAblationEntry E = RunAblationBucket(
					TEXT("DynamicLights"),
					Inventory.DynamicShadowLightComponents.Num(),
					Report.MedianFrameMs,
					Report.MedianGpuMs,
					Report.MedianGameThreadMs,
					WeakWorld,
					Ctx,
					HeadlessCaptureComp.Get(),
					bHardwareRhi,
					AblWarmup,
					AblSamples,
					[&]()
					{
						for (const TWeakObjectPtr<ULightComponent>& WeakL : Inventory.DynamicShadowLightComponents)
						{
							if (ULightComponent* L = WeakL.Get())
							{
								SavedLights.Add({ WeakL, L->IsVisible(), static_cast<bool>(L->CastShadows) });
								L->SetCastShadows(false);
							}
						}
					},
					[&]()
					{
						for (const FSavedLightState& S : SavedLights)
						{
							if (ULightComponent* L = S.Light.Get())
							{
								L->SetCastShadows(S.bWasCastShadows);
							}
						}
					},
					&bAblationWorldInvalidated);
				if (!bAblationWorldInvalidated)
				{
					Report.AblationResults.Add(E);
				}
			}

			// 8g. HiddenSimulatingComponents bucket (PIE Drop #1: unsuspended cloth on hidden actors/components).
			if (Inventory.HiddenSimulatingClothComponents.Num() > 0 && !bAblationWorldInvalidated && WeakWorld.IsValid())
			{
				TArray<FSavedClothState> SavedHiddenCloths;
				const FPerfSubsystemAblationEntry E = RunAblationBucket(
					TEXT("HiddenSimulatingComponents"),
					Inventory.HiddenSimulatingClothComponents.Num(),
					Report.MedianFrameMs,
					Report.MedianGpuMs,
					Report.MedianGameThreadMs,
					WeakWorld,
					Ctx,
					HeadlessCaptureComp.Get(),
					bHardwareRhi,
					AblWarmup,
					AblSamples,
					[&]()
					{
						for (const TWeakObjectPtr<UPrimitiveComponent>& WeakP : Inventory.HiddenSimulatingClothComponents)
						{
							if (UPrimitiveComponent* P = WeakP.Get())
							{
								FSavedClothState S;
								S.Comp = WeakP;
								S.bWasVisible = P->IsVisible();
								S.bWasTickEnabled = P->IsComponentTickEnabled();
								if (USkeletalMeshComponent* Skel = Cast<USkeletalMeshComponent>(P))
								{
									S.bIsSkelMesh = true;
									S.bWasSuspended = Skel->IsClothingSimulationSuspended();
									Skel->SuspendClothingSimulation();
								}
								else
								{
									InvokeZeroArgBoolUFunction(P, TEXT("IsSimulationSuspended"), S.bWasSuspended);
									InvokeZeroArgVoidUFunction(P, TEXT("SuspendSimulation"));
								}
								P->SetComponentTickEnabled(false);
								SavedHiddenCloths.Add(S);
							}
						}
					},
					[&]()
					{
						for (const FSavedClothState& S : SavedHiddenCloths)
						{
							if (UPrimitiveComponent* P = S.Comp.Get())
							{
								P->SetComponentTickEnabled(S.bWasTickEnabled);
								if (S.bIsSkelMesh)
								{
									if (USkeletalMeshComponent* Skel = Cast<USkeletalMeshComponent>(P))
									{
										if (!S.bWasSuspended)
										{
											Skel->ResumeClothingSimulation();
										}
									}
								}
								else if (!S.bWasSuspended)
								{
									InvokeZeroArgVoidUFunction(P, TEXT("ResumeSimulation"));
								}
							}
						}
					},
					&bAblationWorldInvalidated);
				if (!bAblationWorldInvalidated)
				{
					Report.AblationResults.Add(E);
				}
			}

			// 8h. Per-Actor cost ablation (PIE Drop #2: attributes custom ISceneViewExtension / RDG compute deformers per actor).
			const int32 MaxActorAblations = FMath::Min(4, Inventory.HeavyActorCandidates.Num());
			for (int32 ActIdx = 0; ActIdx < MaxActorAblations && !bAblationWorldInvalidated && WeakWorld.IsValid(); ++ActIdx)
			{
				const FSceneActiveInventory::FCandidateHeavyActor& Cand = Inventory.HeavyActorCandidates[ActIdx];
				AActor* CandActor = Cand.Actor.Get();
				if (!IsValid(CandActor))
				{
					continue;
				}
				struct FSavedActorAblationState
				{
					TWeakObjectPtr<AActor> Actor;
					bool bActorTickEnabled = false;
					TArray<FSavedPrimitiveState> Prims;
					TArray<FSavedClothState> Cloths;
				} SavedActState;

				const FString ActorBucketName = FString::Printf(TEXT("Actor:%s"), *Cand.DisplayName);
				const FPerfSubsystemAblationEntry ActEntry = RunAblationBucket(
					ActorBucketName,
					Cand.ComponentCount,
					Report.MedianFrameMs,
					Report.MedianGpuMs,
					Report.MedianGameThreadMs,
					WeakWorld,
					Ctx,
					HeadlessCaptureComp.Get(),
					bHardwareRhi,
					AblWarmup,
					AblSamples,
					[&]()
					{
						if (AActor* A = Cand.Actor.Get())
						{
							SavedActState.Actor = A;
							SavedActState.bActorTickEnabled = A->IsActorTickEnabled();
							A->SetActorTickEnabled(false);
							TInlineComponentArray<UPrimitiveComponent*> ActorPrims(A);
							for (UPrimitiveComponent* P : ActorPrims)
							{
								if (!IsValid(P) || !P->IsRegistered())
								{
									continue;
								}
								FSavedPrimitiveState PS;
								PS.Comp = P;
								PS.bWasVisible = P->IsVisible();
								PS.bWasTickEnabled = P->IsComponentTickEnabled();
								if (IsNiagaraComponentByClassName(P) && InvokeZeroArgBoolUFunction(P, TEXT("IsPaused"), PS.bWasNiagaraPaused))
								{
									InvokeOneBoolArgVoidUFunction(P, TEXT("SetPaused"), true);
									PS.bTouchedNiagaraPause = true;
								}
								if (IsChaosClothComponent(P) && InvokeZeroArgBoolUFunction(P, TEXT("IsSimulationSuspended"), PS.bWasChaosClothSuspended))
								{
									InvokeZeroArgVoidUFunction(P, TEXT("SuspendSimulation"));
									PS.bTouchedChaosClothSuspend = true;
								}
								if (USkeletalMeshComponent* Skel = Cast<USkeletalMeshComponent>(P))
								{
									if (!Skel->bDisableClothSimulation && !Skel->IsClothingSimulationSuspended())
									{
										FSavedClothState CS;
										CS.Comp = P;
										CS.bIsSkelMesh = true;
										CS.bWasSuspended = false;
										Skel->SuspendClothingSimulation();
										SavedActState.Cloths.Add(CS);
									}
								}
								SavedActState.Prims.Add(PS);
								P->SetVisibility(false, /*bPropagateToChildren=*/false);
								P->SetComponentTickEnabled(false);
							}
						}
					},
					[&]()
					{
						for (const FSavedPrimitiveState& PS : SavedActState.Prims)
						{
							if (UPrimitiveComponent* P = PS.Comp.Get())
							{
								P->SetVisibility(PS.bWasVisible, /*bPropagateToChildren=*/false);
								P->SetComponentTickEnabled(PS.bWasTickEnabled);
								if (PS.bTouchedNiagaraPause)
								{
									InvokeOneBoolArgVoidUFunction(P, TEXT("SetPaused"), PS.bWasNiagaraPaused);
								}
								if (PS.bTouchedChaosClothSuspend && !PS.bWasChaosClothSuspended)
								{
									InvokeZeroArgVoidUFunction(P, TEXT("ResumeSimulation"));
								}
							}
						}
						for (const FSavedClothState& CS : SavedActState.Cloths)
						{
							if (USkeletalMeshComponent* Skel = Cast<USkeletalMeshComponent>(CS.Comp.Get()))
							{
								if (!CS.bWasSuspended)
								{
									Skel->ResumeClothingSimulation();
								}
							}
						}
						if (AActor* A = SavedActState.Actor.Get())
						{
							A->SetActorTickEnabled(SavedActState.bActorTickEnabled);
						}
					},
					&bAblationWorldInvalidated);
				if (!bAblationWorldInvalidated)
				{
					Report.TopActorCosts.Add(ActEntry);
				}
			}
			Report.TopActorCosts.Sort([](const FPerfSubsystemAblationEntry& A, const FPerfSubsystemAblationEntry& B)
			{
				return A.DeltaFrameMs > B.DeltaFrameMs;
			});

			// 8i. 180-degree Empty-Sky Frustum-Cull Probe (pitches camera straight up above scene bounds WITHOUT hiding any actors
			// to catch custom ISceneViewExtension RDG compute passes that dispatch across all actors ignoring view frustum culling).
			if (bHardwareRhi && !bAblationWorldInvalidated && WeakWorld.IsValid())
			{
				const FBox VisBounds = ComputeWorldVisibleMeshBounds(WeakWorld.Get(), Ctx.bIsPieWorld);
				const double SkyZ = (VisBounds.IsValid ? VisBounds.Max.Z : Ctx.CamLoc.Z) + 8000.0;
				const FVector SkyCamLoc(Ctx.CamLoc.X, Ctx.CamLoc.Y, SkyZ);
				const FRotator SkyCamRot(89.0, Ctx.CamRot.Yaw, 0.0);

				FResolvedCameraAndViewport SkyCtx = Ctx;
				SkyCtx.CamLoc = SkyCamLoc;
				SkyCtx.CamRot = SkyCamRot;

				bool bUsedEditorSkyCam = false;
				FVector PrevEdLoc = FVector::ZeroVector;
				FRotator PrevEdRot = FRotator::ZeroRotator;
#if WITH_EDITOR
				bool PrevEdVolCloud = false;
				bool PrevEdAtmos = false;
				bool PrevEdFog = false;
				bool PrevEdVolFog = false;
				if (Ctx.EditorViewportClient != nullptr && GEditor != nullptr &&
					GEditor->GetLevelViewportClients().Contains(Ctx.EditorViewportClient))
				{
					PrevEdLoc = Ctx.EditorViewportClient->GetViewLocation();
					PrevEdRot = Ctx.EditorViewportClient->GetViewRotation();
					PrevEdVolCloud = Ctx.EditorViewportClient->EngineShowFlags.Cloud != 0;
					PrevEdAtmos = Ctx.EditorViewportClient->EngineShowFlags.Atmosphere != 0;
					PrevEdFog = Ctx.EditorViewportClient->EngineShowFlags.Fog != 0;
					PrevEdVolFog = Ctx.EditorViewportClient->EngineShowFlags.VolumetricFog != 0;
					Ctx.EditorViewportClient->SetViewLocation(SkyCamLoc);
					Ctx.EditorViewportClient->SetViewRotation(SkyCamRot);
					Ctx.EditorViewportClient->EngineShowFlags.SetCloud(false);
					Ctx.EditorViewportClient->EngineShowFlags.SetAtmosphere(false);
					Ctx.EditorViewportClient->EngineShowFlags.SetFog(false);
					Ctx.EditorViewportClient->EngineShowFlags.SetVolumetricFog(false);
					bUsedEditorSkyCam = true;
				}
#endif
				TStrongObjectPtr<UTextureRenderTarget2D> TempSkyRT;
				TStrongObjectPtr<USceneCaptureComponent2D> TempSkyCap;
				USceneCaptureComponent2D* ActiveSkyCapture = HeadlessCaptureComp.Get();
				bool bSavedHeadlessSkyFlags = false;
				bool PrevHeadlessVolCloud = false;
				bool PrevHeadlessAtmos = false;
				bool PrevHeadlessFog = false;
				bool PrevHeadlessVolFog = false;
				if (ActiveSkyCapture != nullptr)
				{
					PrevHeadlessVolCloud = ActiveSkyCapture->ShowFlags.Cloud != 0;
					PrevHeadlessAtmos = ActiveSkyCapture->ShowFlags.Atmosphere != 0;
					PrevHeadlessFog = ActiveSkyCapture->ShowFlags.Fog != 0;
					PrevHeadlessVolFog = ActiveSkyCapture->ShowFlags.VolumetricFog != 0;
					bSavedHeadlessSkyFlags = true;
					ActiveSkyCapture->ShowFlags.SetCloud(false);
					ActiveSkyCapture->ShowFlags.SetAtmosphere(false);
					ActiveSkyCapture->ShowFlags.SetFog(false);
					ActiveSkyCapture->ShowFlags.SetVolumetricFog(false);
					ActiveSkyCapture->SetWorldLocationAndRotation(SkyCamLoc, SkyCamRot);
				}
				else if (!bUsedEditorSkyCam && WeakWorld.IsValid() && WeakWorld->Scene != nullptr)
				{
					// In live PIE, avoid teleporting gameplay Pawn/PlayerController; measure empty-sky view via a transient
					// SceneCapture2D matching HeadlessCaptureComp's resolution/Lumen/HWRT setup (suppressing volumetric sky raymarch).
					SkyCtx.WeakGameViewport.Reset();
					TempSkyRT.Reset(NewObject<UTextureRenderTarget2D>(GetTransientPackage(), NAME_None, RF_Transient));
					TempSkyRT->RenderTargetFormat = ETextureRenderTargetFormat::RTF_RGBA16f;
					TempSkyRT->ClearColor = FLinearColor::Black;
					TempSkyRT->bAutoGenerateMips = false;
					TempSkyRT->InitAutoFormat(FMath::Clamp(Ctx.ViewportResolution.X, 256, 7680), FMath::Clamp(Ctx.ViewportResolution.Y, 256, 4320));
					TempSkyRT->UpdateResourceImmediate(true);

					TempSkyCap.Reset(NewObject<USceneCaptureComponent2D>(WeakWorld.Get(), NAME_None, RF_Transient));
					TempSkyCap->ProjectionType = ECameraProjectionMode::Perspective;
					TempSkyCap->FOVAngle = Ctx.FovDeg;
					TempSkyCap->CaptureSource = ESceneCaptureSource::SCS_FinalToneCurveHDR;
					TempSkyCap->bCaptureEveryFrame = false;
					TempSkyCap->bCaptureOnMovement = false;
					TempSkyCap->bAlwaysPersistRenderingState = true;
					TempSkyCap->bUseRayTracingIfEnabled = bRayTracingEnabled;
					TempSkyCap->TextureTarget = TempSkyRT.Get();
					TempSkyCap->ShowFlags = FEngineShowFlags(ESFIM_Game);
					ApplyViewMode(VMI_Lit, /*bPerspective=*/true, TempSkyCap->ShowFlags);
					TempSkyCap->ShowFlags.SetMotionBlur(false);
					TempSkyCap->ShowFlags.SetCloud(false);
					TempSkyCap->ShowFlags.SetAtmosphere(false);
					TempSkyCap->ShowFlags.SetFog(false);
					TempSkyCap->ShowFlags.SetVolumetricFog(false);
					TempSkyCap->PostProcessBlendWeight = 1.0f;
					TempSkyCap->PostProcessSettings.bOverride_DynamicGlobalIlluminationMethod = true;
					TempSkyCap->PostProcessSettings.DynamicGlobalIlluminationMethod =
						static_cast<EDynamicGlobalIlluminationMethod::Type>(FMath::Clamp(GetCVarIntOrDefault(TEXT("r.DynamicGlobalIlluminationMethod"), 1), 0, 3));
					TempSkyCap->PostProcessSettings.bOverride_ReflectionMethod = true;
					TempSkyCap->PostProcessSettings.ReflectionMethod =
						static_cast<EReflectionMethod::Type>(FMath::Clamp(GetCVarIntOrDefault(TEXT("r.ReflectionMethod"), 1), 0, 2));
					TempSkyCap->RegisterComponentWithWorld(WeakWorld.Get());
					TempSkyCap->SetWorldLocationAndRotation(SkyCamLoc, SkyCamRot);
					ActiveSkyCapture = TempSkyCap.Get();
				}

				ON_SCOPE_EXIT
				{
#if WITH_EDITOR
					if (bUsedEditorSkyCam && Ctx.EditorViewportClient != nullptr && GEditor != nullptr &&
						GEditor->GetLevelViewportClients().Contains(Ctx.EditorViewportClient))
					{
						Ctx.EditorViewportClient->SetViewLocation(PrevEdLoc);
						Ctx.EditorViewportClient->SetViewRotation(PrevEdRot);
						Ctx.EditorViewportClient->EngineShowFlags.SetCloud(PrevEdVolCloud);
						Ctx.EditorViewportClient->EngineShowFlags.SetAtmosphere(PrevEdAtmos);
						Ctx.EditorViewportClient->EngineShowFlags.SetFog(PrevEdFog);
						Ctx.EditorViewportClient->EngineShowFlags.SetVolumetricFog(PrevEdVolFog);
					}
#endif
					if (HeadlessCaptureComp.IsValid())
					{
						if (bSavedHeadlessSkyFlags)
						{
							HeadlessCaptureComp->ShowFlags.SetCloud(PrevHeadlessVolCloud);
							HeadlessCaptureComp->ShowFlags.SetAtmosphere(PrevHeadlessAtmos);
							HeadlessCaptureComp->ShowFlags.SetFog(PrevHeadlessFog);
							HeadlessCaptureComp->ShowFlags.SetVolumetricFog(PrevHeadlessVolFog);
						}
						HeadlessCaptureComp->SetWorldLocationAndRotation(Ctx.CamLoc, Ctx.CamRot);
					}
					if (TempSkyCap.IsValid())
					{
						TempSkyCap->TextureTarget = nullptr;
						TempSkyCap->DestroyComponent();
					}
					if (TempSkyRT.IsValid())
					{
						TempSkyRT->ReleaseResource();
					}
					if (bHardwareRhi)
					{
						FlushRenderingCommands();
					}
				};

				const FFrameTimingBatch SkyBatch = RunTimingBatch(
					WeakWorld, SkyCtx, ActiveSkyCapture, bHardwareRhi, /*Warmup=*/1, /*Samples=*/FMath::Clamp(AblSamples, 2, 6));
				if (!SkyBatch.bWorldInvalidated && WeakWorld.IsValid() && SkyBatch.FrameMs.Num() > 0)
				{
					Report.EmptySkyFrameMs = ComputePercentile(SkyBatch.FrameMs, 0.50f);
					Report.EmptySkyGpuMs = ComputePercentile(SkyBatch.GpuMs, 0.50f);
					const bool bFrustumActuallyEmptied = (Report.DrawCalls <= 0) || (SkyBatch.LastDrawCalls <= FMath::Max(24, Report.DrawCalls / 4));
					bool bHasNonStockDeformerOrComputePass = (Report.ActiveMeshDeformerCount > 0);
					for (const FPerfGpuPassEntry& PEntry : Report.TopPasses)
					{
						if (PEntry.ExclusiveSelfMs < 1.5f) continue;
						const FString PL = (PEntry.FullPath + TEXT(" ") + PEntry.EventName).ToLower();
						if (!PL.Contains(TEXT("postprocessing")) && !PL.Contains(TEXT("lumen")) &&
							!PL.Contains(TEXT("shadow")) && !PL.Contains(TEXT("basepass")) &&
							!PL.Contains(TEXT("prepass")) && !PL.Contains(TEXT("tonemap")) &&
							!PL.Contains(TEXT("tsr")) && !PL.Contains(TEXT("taa")) &&
							!PL.Contains(TEXT("bloom")) && !PL.Contains(TEXT("virtualtexture")))
						{
							bHasNonStockDeformerOrComputePass = true;
							break;
						}
					}
					if (bFrustumActuallyEmptied &&
						bHasNonStockDeformerOrComputePass &&
						Report.MedianGpuMs >= FMath::Max(Config.MinPassMsForDominanceAlert, 6.0f) &&
						Report.EmptySkyGpuMs >= Report.MedianGpuMs * 0.65f &&
						Report.ActiveSceneViewExtensionCount > 0)
					{
						AddUniqueFailureCode(Report, TEXT("PERF_UNFRUSTUM_CULLED_COMPUTE_DISPATCH"));
					}
				}
				else if (SkyBatch.bWorldInvalidated || !WeakWorld.IsValid())
				{
					bAblationWorldInvalidated = true;
				}
			}

			if (bAblationWorldInvalidated || !WeakWorld.IsValid())
			{
				Report.bPassed = false;
				AddUniqueFailureCode(Report, TEXT("PERF_INVALID_WORLD"));
				Report.FailureCode = TEXT("PERF_INVALID_WORLD");
				Report.SummaryLog = TEXT("[AgentDataOptics — PerfOptics] Aborted: profiled world was destroyed or invalidated during subsystem ablation.");
				return Report;
			}

			Report.AblationResults.Sort([](const FPerfSubsystemAblationEntry& A, const FPerfSubsystemAblationEntry& B)
			{
				return A.DeltaFrameMs > B.DeltaFrameMs;
			});
			if (Report.AblationResults.Num() > 0 && Report.AblationResults[0].DeltaFrameMs > 0.0f)
			{
				Report.TopAblationCulprit = FString::Printf(
					TEXT("%s (-%.2f ms, %.1f%%)"),
					*Report.AblationResults[0].BucketName,
					Report.AblationResults[0].DeltaFrameMs,
					Report.AblationResults[0].CostSharePct);
			}
			else if (Report.TopActorCosts.Num() > 0 && Report.TopActorCosts[0].DeltaFrameMs > 0.0f)
			{
				Report.TopAblationCulprit = FString::Printf(
					TEXT("%s (-%.2f ms, %.1f%%)"),
					*Report.TopActorCosts[0].BucketName,
					Report.TopActorCosts[0].DeltaFrameMs,
					Report.TopActorCosts[0].CostSharePct);
			}
		}

		// 9. Evaluate pass/fail gates (30 FPS hard floor + hardware-invariant structural bounds with noise floors).
		if (Config.MaxFrameTimeMs > 0.0f && Report.MedianFrameMs > Config.MaxFrameTimeMs)
		{
			if (Report.PrimaryBottleneckThread == TEXT("GameThread"))
			{
				AddUniqueFailureCode(Report, TEXT("PERF_GAME_THREAD_BOUND"));
			}
			else if (Report.PrimaryBottleneckThread == TEXT("RenderThread") || Report.PrimaryBottleneckThread == TEXT("RHIThread"))
			{
				AddUniqueFailureCode(Report, TEXT("PERF_RENDER_THREAD_BOUND"));
			}
			else
			{
				AddUniqueFailureCode(Report, TEXT("PERF_GPU_FRAME_BUDGET_EXCEEDED"));
			}
		}

		if (Config.MaxHitchRatio > 1.0f &&
			Report.HitchRatio > Config.MaxHitchRatio &&
			(Report.P99FrameMs - Report.MedianFrameMs) >= Config.MinHitchSpikeDeltaMs)
		{
			AddUniqueFailureCode(Report, TEXT("PERF_FRAME_HITCH_SPIKE"));
		}

		if (Config.MaxSinglePassDominancePct > 0.0f &&
			Report.TopSelfPassDominancePct > Config.MaxSinglePassDominancePct &&
			Report.TopSelfPassMs >= Config.MinPassMsForDominanceAlert)
		{
			AddUniqueFailureCode(Report, TEXT("PERF_SINGLE_PASS_DOMINANCE"));
		}

		if (Report.bRanSubsystemAblation &&
			Config.MaxOffscreenCostFraction > 0.0f &&
			Report.OffscreenCostFraction > Config.MaxOffscreenCostFraction &&
			Report.OffscreenAblationDeltaMs >= Config.MinOffscreenDeltaMsForAlert)
		{
			AddUniqueFailureCode(Report, TEXT("PERF_OFFSCREEN_ACTOR_COST_LEAK"));
		}

		if (Report.TextureStreamingOverBudgetMb > FMath::Max(0.0f, Config.MaxTextureStreamingOverBudgetMb) + 0.5f)
		{
			AddUniqueFailureCode(Report, TEXT("PERF_TEXTURE_STREAMING_OVER_BUDGET"));
		}

		if (bHardwareRhi && Config.MaxShaderComplexityHotspotFraction < 1.0f &&
			Report.ShaderComplexityHotspotFraction > Config.MaxShaderComplexityHotspotFraction)
		{
			AddUniqueFailureCode(Report, TEXT("PERF_SHADER_COMPLEXITY_HOTSPOT"));
		}

		if (bHardwareRhi && Config.MaxQuadOverdrawHotspotFraction < 1.0f &&
			Report.QuadOverdrawHotspotFraction > Config.MaxQuadOverdrawHotspotFraction)
		{
			AddUniqueFailureCode(Report, TEXT("PERF_QUAD_OVERDRAW_HOTSPOT"));
		}

		if (Report.HiddenSimulatingClothCount > 0)
		{
			AddUniqueFailureCode(Report, TEXT("PERF_HIDDEN_COMPONENT_SIMULATION_LEAK"));
		}

		if (Report.PsoPrecompilesRemaining > 0)
		{
			AddUniqueFailureCode(Report, TEXT("PERF_PSO_COMPILES_PENDING"));
		}

		Report.bPassed = (Report.FailureCodes.Num() == 0);
		Report.FailureCode = Report.bPassed ? TEXT("NONE") : Report.FailureCodes[0];

		// 10. Render optional 4-panel Perf Optics Diagnostic Strip PNG.
		if (Config.bCaptureDiagnosticStrip && !Config.OptionalDiagnosticStripPngPath.IsEmpty())
		{
			if (ComposePerfOpticsDiagnosticStripPng(
				Config.OptionalDiagnosticStripPngPath,
				StripRes,
				BeautyPanel,
				ShaderPanel,
				QuadPanel,
				Report,
				Config))
			{
				Report.DiagnosticStripPngPath = FPaths::ConvertRelativePathToFull(Config.OptionalDiagnosticStripPngPath);
			}
		}

		// 11. Serialize full report JSON and optionally persist to disk for wave-to-wave CompareFramePerformanceOptics.
		Report.ReportJson = SerializePerfOpticsReportToJson(Report);
		if (!Config.OptionalOutputJsonPath.IsEmpty())
		{
			const FString FullJsonPath = FPaths::ConvertRelativePathToFull(Config.OptionalOutputJsonPath);
			const FString Dir = FPaths::GetPath(FullJsonPath);
			if (!Dir.IsEmpty())
			{
				IFileManager::Get().MakeDirectory(*Dir, /*Tree=*/true);
			}
			if (FFileHelper::SaveStringToFile(Report.ReportJson, *FullJsonPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
			{
				Report.ReportJsonPath = FullJsonPath;
			}
		}

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — PerfOptics] %s (%s | Mode=%s | %.1f FPS | Frame p50=%.2fms p99=%.2fms Hitch=%.2fx | GT=%.2fms RT=%.2fms RHI=%.2fms GPU=%.2fms Bot=%s | TopPass=%s %.2fms (%.1f%%) | Draws=%d Prims=%d | ShaderHot=%.1f%% OverdrawHot=%.1f%% | Deformers=%d SVE=%d HiddenCloth=%d Offscreen=%d | TopTick=[%s] | TexOver=%.1fMB | PSO=%d)"),
			Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
			*Report.FailureCode,
			*Report.ExecutionMode,
			Report.MedianFps,
			Report.MedianFrameMs,
			Report.P99FrameMs,
			Report.HitchRatio,
			Report.MedianGameThreadMs,
			Report.MedianRenderThreadMs,
			Report.MedianRhiThreadMs,
			Report.MedianGpuMs,
			*Report.PrimaryBottleneckThread,
			Report.TopSelfPassName.IsEmpty() ? TEXT("None") : *Report.TopSelfPassName,
			Report.TopSelfPassMs,
			Report.TopSelfPassDominancePct,
			Report.DrawCalls,
			Report.Primitives,
			Report.ShaderComplexityHotspotFraction * 100.0f,
			Report.QuadOverdrawHotspotFraction * 100.0f,
			Report.ActiveMeshDeformerCount,
			Report.ActiveSceneViewExtensionCount,
			Report.HiddenSimulatingClothCount,
			Report.OffscreenActiveDeformerCount,
			Report.TopTickingActorSummary.IsEmpty() ? TEXT("None") : *Report.TopTickingActorSummary,
			Report.TextureStreamingOverBudgetMb,
			Report.PsoPrecompilesRemaining);
		if (Report.Warnings.Num() > 0)
		{
			Report.SummaryLog += TEXT(" | WARNING: ") + FString::Join(Report.Warnings, TEXT(" "));
		}

		return Report;
	}

	/** Lists every way two reports did not measure the same thing. Empty means like for like. */
	static TArray<FString> FindPerfSceneDifferences(const FPerfOpticsReport& A, const FPerfOpticsReport& B)
	{
		TArray<FString> Out;
		auto AddIfTextDiffers = [&Out](const TCHAR* What, const FString& X, const FString& Y)
		{
			if (X != Y && !X.IsEmpty() && !Y.IsEmpty())
			{
				Out.Add(FString::Printf(TEXT("%s: %s, then %s"), What, *X, *Y));
			}
		};
		AddIfTextDiffers(TEXT("Map"), A.MapName, B.MapName);
		AddIfTextDiffers(TEXT("Way of running"), A.ExecutionMode, B.ExecutionMode);
		AddIfTextDiffers(TEXT("Graphics card"), A.GpuAdapterName, B.GpuAdapterName);
		AddIfTextDiffers(TEXT("Quality settings"), A.ScalabilitySummary, B.ScalabilitySummary);
		AddIfTextDiffers(TEXT("GPU time source"), A.GpuTimeSource, B.GpuTimeSource);

		if (A.ViewportResolution != B.ViewportResolution && A.ViewportResolution.X > 0 && B.ViewportResolution.X > 0)
		{
			Out.Add(FString::Printf(TEXT("Window size: %dx%d, then %dx%d"),
				A.ViewportResolution.X, A.ViewportResolution.Y, B.ViewportResolution.X, B.ViewportResolution.Y));
		}
		if (!FMath::IsNearlyEqual(A.ScreenPercentage, B.ScreenPercentage, 0.5f))
		{
			Out.Add(FString::Printf(TEXT("Screen percentage: %.0f, then %.0f"), A.ScreenPercentage, B.ScreenPercentage));
		}
		if (A.bHwrtEnabled != B.bHwrtEnabled)
		{
			Out.Add(FString::Printf(TEXT("Hardware ray tracing: %s, then %s"),
				A.bHwrtEnabled ? TEXT("on") : TEXT("off"), B.bHwrtEnabled ? TEXT("on") : TEXT("off")));
		}

		// Reports saved before the map and camera were stored can't be checked for them.
		if (A.MapName.IsEmpty() || B.MapName.IsEmpty())
		{
			Out.Add(TEXT("Map and camera: not saved in at least one report, so they can't be compared"));
		}
		else
		{
			const double MovedCm = FVector::Dist(A.CameraLocation, B.CameraLocation);
			const double TurnedDeg = FMath::RadiansToDegrees(A.CameraRotation.Quaternion().AngularDistance(B.CameraRotation.Quaternion()));
			if (MovedCm > 10.0 || TurnedDeg > 1.0 || FMath::Abs(A.CameraFovDeg - B.CameraFovDeg) > 0.5f)
			{
				Out.Add(FString::Printf(TEXT("Camera: moved %.0f cm, turned %.1f degrees, field of view %.0f, then %.0f"),
					MovedCm, TurnedDeg, A.CameraFovDeg, B.CameraFovDeg));
			}
		}

		auto AddIfCountDiffers = [&Out](const TCHAR* What, int32 X, int32 Y, float Share, int32 AtLeast)
		{
			const int32 Delta = FMath::Abs(X - Y);
			if (Delta >= AtLeast && Delta > Share * FMath::Min(X, Y))
			{
				Out.Add(FString::Printf(TEXT("%s: %d, then %d"), What, X, Y));
			}
		};
		AddIfCountDiffers(TEXT("Visible objects"), A.TotalVisibleMeshComponents, B.TotalVisibleMeshComponents, 0.10f, 3);
		AddIfCountDiffers(TEXT("Draw calls"), A.DrawCalls, B.DrawCalls, 0.25f, 20);
		return Out;
	}

	FPerfOpticsDiffReport CompareFramePerformanceReports(
		const FPerfOpticsReport& Baseline,
		const FPerfOpticsReport& Current,
		float RegressionThresholdPct)
	{
		FPerfOpticsDiffReport Diff;
		Diff.bValid = true;
		Diff.BaselineMedianFrameMs = Baseline.MedianFrameMs;
		Diff.CurrentMedianFrameMs = Current.MedianFrameMs;
		Diff.DeltaMedianFrameMs = Current.MedianFrameMs - Baseline.MedianFrameMs;
		Diff.BaselineMedianGpuMs = Baseline.MedianGpuMs;
		Diff.CurrentMedianGpuMs = Current.MedianGpuMs;
		Diff.DeltaMedianGpuMs = Current.MedianGpuMs - Baseline.MedianGpuMs;
		Diff.SpeedupFactor = (Current.MedianFrameMs > 1.0e-3f && Baseline.MedianFrameMs > 1.0e-3f)
			? (Baseline.MedianFrameMs / Current.MedianFrameMs)
			: 1.0f;
		Diff.DeltaDrawCalls = Current.DrawCalls - Baseline.DrawCalls;
		Diff.DeltaPrimitives = Current.Primitives - Baseline.Primitives;
		Diff.DeltaActiveMeshDeformerCount = Current.ActiveMeshDeformerCount - Baseline.ActiveMeshDeformerCount;
		Diff.DeltaShaderComplexityHotspotFraction = Current.ShaderComplexityHotspotFraction - Baseline.ShaderComplexityHotspotFraction;
		Diff.DeltaQuadOverdrawHotspotFraction = Current.QuadOverdrawHotspotFraction - Baseline.QuadOverdrawHotspotFraction;

		const float SafeThreshPct = FMath::Max(0.0f, RegressionThresholdPct);
		const bool bFrameRegressed = (Diff.DeltaMedianFrameMs >= 0.5f) &&
			((Baseline.MedianFrameMs <= 0.05f) || (((Diff.DeltaMedianFrameMs / Baseline.MedianFrameMs) * 100.0f) > SafeThreshPct));
		const bool bGpuRegressed = (Diff.DeltaMedianGpuMs >= 0.5f) &&
			((Baseline.MedianGpuMs <= 0.05f) || (((Diff.DeltaMedianGpuMs / Baseline.MedianGpuMs) * 100.0f) > SafeThreshPct));
		Diff.bRegressed = bFrameRegressed || bGpuRegressed;
		Diff.SceneDifferences = FindPerfSceneDifferences(Baseline, Current);
		Diff.bLikeForLike = Diff.SceneDifferences.Num() == 0;

		TMap<FString, const FPerfGpuPassEntry*> BaseMap;
		TMap<FString, const FPerfGpuPassEntry*> CurrMap;
		TSet<FString> AllKeys;
		for (const FPerfGpuPassEntry& P : Baseline.TopPasses)
		{
			const FString NormPath = PerfOpticsInternal::StripVolatileFramePrefix(P.FullPath.IsEmpty() ? P.EventName : P.FullPath);
			const FString Key = P.Queue + TEXT("|") + NormPath;
			BaseMap.Add(Key, &P);
			AllKeys.Add(Key);
		}
		for (const FPerfGpuPassEntry& P : Current.TopPasses)
		{
			const FString NormPath = PerfOpticsInternal::StripVolatileFramePrefix(P.FullPath.IsEmpty() ? P.EventName : P.FullPath);
			const FString Key = P.Queue + TEXT("|") + NormPath;
			CurrMap.Add(Key, &P);
			AllKeys.Add(Key);
		}

		// Some pass names hold the render size. At another window size they are still the same pass, as long as only one
		// on each side is left without a partner.
		{
			TMap<FString, TArray<FString>> OnlyBefore, OnlyAfter;
			for (const FString& Key : AllKeys)
			{
				const FString Plain = PerfOpticsInternal::StripSizes(Key);
				if (Plain == Key || (BaseMap.Contains(Key) && CurrMap.Contains(Key))) continue;
				(BaseMap.Contains(Key) ? OnlyBefore : OnlyAfter).FindOrAdd(Plain).Add(Key);
			}
			for (const TPair<FString, TArray<FString>>& Pair : OnlyBefore)
			{
				const TArray<FString>* After = OnlyAfter.Find(Pair.Key);
				if (!After || Pair.Value.Num() != 1 || After->Num() != 1) continue;
				CurrMap.Add(Pair.Value[0], CurrMap.FindAndRemoveChecked((*After)[0]));
				AllKeys.Remove((*After)[0]);
			}
		}

		// Bound passes missing from a truncated TopPasses list against that side's TruncatedPassFloorMs
		// so passes merely crossing the truncation cutoff never register as phantom improvements or regressions.
		const float BaseFloorMs = FMath::Max(0.0f, Baseline.TruncatedPassFloorMs);
		const float CurrFloorMs = FMath::Max(0.0f, Current.TruncatedPassFloorMs);

		TArray<FPerfPassDeltaEntry> Improved;
		TArray<FPerfPassDeltaEntry> Regressed;
		for (const FString& Key : AllKeys)
		{
			const FPerfGpuPassEntry* B = BaseMap.FindRef(Key);
			const FPerfGpuPassEntry* C = CurrMap.FindRef(Key);
			FPerfPassDeltaEntry D;
			D.EventName = C ? C->EventName : B->EventName;
			D.FullPath = PerfOpticsInternal::StripVolatileFramePrefix(C ? C->FullPath : B->FullPath);
			D.Queue = C ? C->Queue : B->Queue;
			D.BaselineDispatchCount = B ? B->DispatchCount : 0;
			D.CurrentDispatchCount = C ? C->DispatchCount : 0;

			if (B && C)
			{
				D.BaselineSelfMs = B->ExclusiveSelfMs;
				D.CurrentSelfMs = C->ExclusiveSelfMs;
				D.DeltaSelfMs = D.CurrentSelfMs - D.BaselineSelfMs;
				D.DeltaInclusiveMs = C->InclusiveMs - B->InclusiveMs;
			}
			else if (B && !C)
			{
				D.BaselineSelfMs = B->ExclusiveSelfMs;
				if (CurrFloorMs > 0.0f)
				{
					// Current was truncated; true current self-time is in [0, CurrFloorMs].
					if (B->ExclusiveSelfMs <= CurrFloorMs + 0.05f)
					{
						continue;
					}
					D.CurrentSelfMs = CurrFloorMs;
					D.DeltaSelfMs = CurrFloorMs - B->ExclusiveSelfMs;
					D.DeltaInclusiveMs = 0.0f;
				}
				else
				{
					D.CurrentSelfMs = 0.0f;
					D.DeltaSelfMs = -B->ExclusiveSelfMs;
					D.DeltaInclusiveMs = -B->InclusiveMs;
				}
			}
			else if (!B && C)
			{
				D.CurrentSelfMs = C->ExclusiveSelfMs;
				if (BaseFloorMs > 0.0f)
				{
					// Baseline was truncated; true baseline self-time is in [0, BaseFloorMs].
					if (C->ExclusiveSelfMs <= BaseFloorMs + 0.05f)
					{
						continue;
					}
					D.BaselineSelfMs = BaseFloorMs;
					D.DeltaSelfMs = C->ExclusiveSelfMs - BaseFloorMs;
					D.DeltaInclusiveMs = 0.0f;
				}
				else
				{
					D.BaselineSelfMs = 0.0f;
					D.DeltaSelfMs = C->ExclusiveSelfMs;
					D.DeltaInclusiveMs = C->InclusiveMs;
				}
			}

			if (D.DeltaSelfMs < -0.05f)
			{
				Improved.Add(MoveTemp(D));
			}
			else if (D.DeltaSelfMs > 0.05f)
			{
				Regressed.Add(MoveTemp(D));
			}
		}

		Improved.Sort([](const FPerfPassDeltaEntry& A, const FPerfPassDeltaEntry& B)
		{
			return A.DeltaSelfMs < B.DeltaSelfMs;
		});
		Regressed.Sort([](const FPerfPassDeltaEntry& A, const FPerfPassDeltaEntry& B)
		{
			return A.DeltaSelfMs > B.DeltaSelfMs;
		});

		const int32 MaxEntries = 8;
		for (int32 i = 0; i < FMath::Min(MaxEntries, Improved.Num()); ++i)
		{
			Diff.TopImprovedPasses.Add(MoveTemp(Improved[i]));
		}
		for (int32 i = 0; i < FMath::Min(MaxEntries, Regressed.Num()); ++i)
		{
			Diff.TopRegressedPasses.Add(MoveTemp(Regressed[i]));
		}

		Diff.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — PerfOptics Diff] %s | Frame %.2f -> %.2f ms (%+.2f ms, %.2fx) | GPU %.2f -> %.2f ms (%+.2f ms) | Draws %+d | Deformers %+d | ImprovedPasses=%d RegressedPasses=%d"),
			Diff.bRegressed ? TEXT("REGRESSED") : TEXT("OK"),
			Diff.BaselineMedianFrameMs,
			Diff.CurrentMedianFrameMs,
			Diff.DeltaMedianFrameMs,
			Diff.SpeedupFactor,
			Diff.BaselineMedianGpuMs,
			Diff.CurrentMedianGpuMs,
			Diff.DeltaMedianGpuMs,
			Diff.DeltaDrawCalls,
			Diff.DeltaActiveMeshDeformerCount,
			Diff.TopImprovedPasses.Num(),
			Diff.TopRegressedPasses.Num());
		if (!Diff.bLikeForLike)
		{
			Diff.SummaryLog += FString::Printf(
				TEXT(" | NOT LIKE FOR LIKE: %s. Unless one of these is the change being tested, the times can't be blamed on it."),
				*FString::Join(Diff.SceneDifferences, TEXT("; ")));
		}

		return Diff;
	}

	FPerfOpticsDiffReport CompareFramePerformanceOptics(
		const FString& BaselineJsonPathOrJson,
		const FString& CurrentJsonPathOrJson,
		float RegressionThresholdPct)
	{
		FPerfOpticsReport BaseRep;
		FPerfOpticsReport CurrRep;
		if (!DeserializePerfOpticsReportFromJson(BaselineJsonPathOrJson, BaseRep))
		{
			FPerfOpticsDiffReport Err;
			Err.bValid = false;
			Err.SummaryLog = TEXT("[AgentDataOptics — PerfOptics Diff] Failed to parse Baseline JSON or file path.");
			return Err;
		}
		if (!DeserializePerfOpticsReportFromJson(CurrentJsonPathOrJson, CurrRep))
		{
			FPerfOpticsDiffReport Err;
			Err.bValid = false;
			Err.SummaryLog = TEXT("[AgentDataOptics — PerfOptics Diff] Failed to parse Current JSON or file path.");
			return Err;
		}
		return CompareFramePerformanceReports(BaseRep, CurrRep, RegressionThresholdPct);
	}

	void AggregateProfileGpuPassSamplesMedian(
		const TArray<TArray<FPerfGpuPassEntry>>& PerFramePasses,
		TArray<FPerfGpuPassEntry>& OutMedianPasses)
	{
		using namespace PerfOpticsInternal;
		OutMedianPasses.Reset();
		const int32 NumSamples = PerFramePasses.Num();
		if (NumSamples == 0)
		{
			return;
		}
		if (NumSamples == 1)
		{
			OutMedianPasses = PerFramePasses[0];
			return;
		}

		struct FAccumPass
		{
			FPerfGpuPassEntry Template;
			TArray<float> SelfSamples;
			TArray<float> IncSamples;
			TArray<float> DispatchSamples;
		};
		TMap<FString, FAccumPass> ByKey;
		for (int32 s = 0; s < NumSamples; ++s)
		{
			for (const FPerfGpuPassEntry& P : PerFramePasses[s])
			{
				const FString NormPath = StripVolatileFramePrefix(P.FullPath.IsEmpty() ? P.EventName : P.FullPath);
				const FString Key = P.Queue + TEXT("|") + NormPath;
				FAccumPass& Acc = ByKey.FindOrAdd(Key);
				if (Acc.SelfSamples.Num() == 0)
				{
					Acc.Template = P;
					Acc.Template.FullPath = NormPath;
					Acc.SelfSamples.Init(0.0f, NumSamples);
					Acc.IncSamples.Init(0.0f, NumSamples);
					Acc.DispatchSamples.Init(0.0f, NumSamples);
				}
				Acc.SelfSamples[s] += P.ExclusiveSelfMs;
				Acc.IncSamples[s] += P.InclusiveMs;
				Acc.DispatchSamples[s] += static_cast<float>(P.DispatchCount);
			}
		}

		OutMedianPasses.Reserve(ByKey.Num());
		for (TPair<FString, FAccumPass>& Pair : ByKey)
		{
			FAccumPass& Acc = Pair.Value;
			FPerfGpuPassEntry Entry = Acc.Template;
			Entry.ExclusiveSelfMs = ComputePercentile(Acc.SelfSamples, 0.50f);
			Entry.InclusiveMs = ComputePercentile(Acc.IncSamples, 0.50f);
			Entry.DispatchCount = FMath::Max(0, FMath::RoundToInt32(ComputePercentile(Acc.DispatchSamples, 0.50f)));
			if (Entry.DispatchCount > 0 || Entry.ExclusiveSelfMs > 1.0e-4f || Entry.InclusiveMs > 1.0e-4f)
			{
				OutMedianPasses.Add(MoveTemp(Entry));
			}
		}
		OutMedianPasses.Sort([](const FPerfGpuPassEntry& A, const FPerfGpuPassEntry& B)
		{
			const float SA = FMath::IsFinite(A.ExclusiveSelfMs) ? A.ExclusiveSelfMs : 0.0f;
			const float SB = FMath::IsFinite(B.ExclusiveSelfMs) ? B.ExclusiveSelfMs : 0.0f;
			if (SA != SB)
			{
				return SA > SB;
			}
			return A.FullPath < B.FullPath;
		});
	}

	void EvaluateComponentPerfPassDeltasAndBucket(
		const TArray<FPerfGpuPassEntry>& VisiblePasses,
		const TArray<FPerfGpuPassEntry>& HiddenPasses,
		FComponentPerfDeltaReport& InOutReport)
	{
		using namespace PerfOpticsInternal;
		InOutReport.TopAddedGpuPasses.Reset();
		InOutReport.AddedSceneExtensionOrSkinCacheGpuMs = 0.0f;

		const bool bIsClothOrDeformerTarget = InOutReport.bHasActiveClothSim || InOutReport.bHasMeshDeformer;
		auto IsSceneExtensionOrSkinCacheDeformerPass = [bIsClothOrDeformerTarget](const FString& FullPath, const FString& EventName) -> bool
		{
			const FString Combined = (FullPath + TEXT("/") + EventName).ToLower();
			if (Combined.Contains(TEXT("shadowdepths")) || Combined.Contains(TEXT("basepass")))
			{
				return false;
			}
			// Only attribute generic UpdateAllPrimitiveSceneInfos to cloth/deformer post-processing when the target
			// actually owns active cloth or a MeshDeformer (never misclassify plain StaticMeshes!).
			if (Combined.Contains(TEXT("updateallprimitivesceneinfos")))
			{
				return bIsClothOrDeformerTarget;
			}
			return Combined.Contains(TEXT("clothskincontact")) ||
				Combined.Contains(TEXT("skincache")) ||
				Combined.Contains(TEXT("meshdeformer")) ||
				Combined.Contains(TEXT("deformer")) ||
				Combined.Contains(TEXT("sceneviewextension"));
		};

		// Require BOTH VisiblePasses and HiddenPasses to be populated so a partial ProfileGPU capture failure
		// never diffs against an empty baseline and blames the entire scene on TargetComponent!
		if (!VisiblePasses.IsEmpty() && !HiddenPasses.IsEmpty())
		{
			TMap<FString, const FPerfGpuPassEntry*> HidMap;
			for (const FPerfGpuPassEntry& P : HiddenPasses)
			{
				const FString Key = P.Queue + TEXT("|") + StripVolatileFramePrefix(P.FullPath.IsEmpty() ? P.EventName : P.FullPath);
				HidMap.Add(Key, &P);
			}
			TArray<FPerfPassDeltaEntry> AddedPasses;
			for (const FPerfGpuPassEntry& VP : VisiblePasses)
			{
				const FString NormPath = StripVolatileFramePrefix(VP.FullPath.IsEmpty() ? VP.EventName : VP.FullPath);
				const FString Key = VP.Queue + TEXT("|") + NormPath;
				const FPerfGpuPassEntry* HP = HidMap.FindRef(Key);
				// Untruncated pass map: an absent hidden pass truly had 0 dispatches and 0.0 ms baseline self-time!
				const float BaseSelf = HP ? HP->ExclusiveSelfMs : 0.0f;
				const float DeltaSelf = VP.ExclusiveSelfMs - BaseSelf;
				if (DeltaSelf > 0.02f && IsSceneExtensionOrSkinCacheDeformerPass(NormPath, VP.EventName))
				{
					InOutReport.AddedSceneExtensionOrSkinCacheGpuMs += DeltaSelf;
				}
				if (DeltaSelf > 0.05f)
				{
					FPerfPassDeltaEntry D;
					D.EventName = VP.EventName;
					D.FullPath = NormPath;
					D.Queue = VP.Queue;
					D.BaselineSelfMs = BaseSelf;
					D.CurrentSelfMs = VP.ExclusiveSelfMs;
					D.DeltaSelfMs = DeltaSelf;
					D.DeltaInclusiveMs = HP ? (VP.InclusiveMs - HP->InclusiveMs) : VP.InclusiveMs;
					D.BaselineDispatchCount = HP ? HP->DispatchCount : 0;
					D.CurrentDispatchCount = VP.DispatchCount;
					AddedPasses.Add(MoveTemp(D));
				}
			}
			AddedPasses.Sort([](const FPerfPassDeltaEntry& A, const FPerfPassDeltaEntry& B)
			{
				return A.DeltaSelfMs > B.DeltaSelfMs;
			});
			const int32 KeepN = FMath::Min(8, AddedPasses.Num());
			for (int32 i = 0; i < KeepN; ++i)
			{
				InOutReport.TopAddedGpuPasses.Add(MoveTemp(AddedPasses[i]));
			}
		}

		// Classify dominant cost bucket (strictly separating GPU post-cloth / FSceneViewExtension deformer passes
		// from ChaosClothCpu GameThread simulation cost, with no hard GT cliff and gated to cloth/deformer targets).
		const bool bClothDeltaIsGpuDriven =
			InOutReport.bHasActiveClothSim &&
			InOutReport.bUsedHardwareRhi &&
			InOutReport.ClothSimOnlyDeltaGpuMs >= FMath::Max(1.0f, InOutReport.AddedGpuMs * 0.45f) &&
			InOutReport.ClothSimOnlyDeltaGpuMs > FMath::Max(InOutReport.ClothSimOnlyDeltaGameThreadMs, 0.0f) * 2.0f;
		const bool bSceneExtGpuDominates =
			bIsClothOrDeformerTarget &&
			InOutReport.AddedSceneExtensionOrSkinCacheGpuMs >= FMath::Max(1.0f, InOutReport.AddedGpuMs * 0.35f) &&
			// A few ms of GPU work must not hide a larger CPU simulation cost.
			InOutReport.AddedSceneExtensionOrSkinCacheGpuMs >= InOutReport.ClothSimOnlyDeltaGameThreadMs;

		if (InOutReport.AddedFrameMs < 0.5f && InOutReport.AddedGpuMs < 0.5f && InOutReport.AddedGameThreadMs < 0.5f)
		{
			InOutReport.PrimaryCostBucket = TEXT("Negligible");
		}
		else if (InOutReport.bHasMeshDeformer &&
			(InOutReport.DeformerOnlyDeltaGpuMs >= FMath::Max(1.0f, InOutReport.AddedGpuMs * 0.45f) ||
			 InOutReport.DeformerOnlyDeltaFrameMs >= FMath::Max(1.0f, InOutReport.AddedFrameMs * 0.45f)))
		{
			InOutReport.PrimaryCostBucket = TEXT("MeshDeformer");
		}
		else if (bSceneExtGpuDominates || bClothDeltaIsGpuDriven)
		{
			InOutReport.PrimaryCostBucket = TEXT("ClothGpuOrPostDeformer");
		}
		else if (InOutReport.RayTracingOnlyDeltaGpuMs >= FMath::Max(1.0f, InOutReport.AddedGpuMs * 0.45f) &&
			InOutReport.RayTracingOnlyDeltaGpuMs >= InOutReport.ShadowOnlyDeltaGpuMs &&
			InOutReport.RayTracingOnlyDeltaGpuMs > InOutReport.ClothSimOnlyDeltaGameThreadMs)
		{
			InOutReport.PrimaryCostBucket = TEXT("RayTracing");
		}
		else if (InOutReport.ShadowOnlyDeltaGpuMs >= FMath::Max(1.0f, InOutReport.AddedGpuMs * 0.45f) &&
			InOutReport.ShadowOnlyDeltaGpuMs > InOutReport.ClothSimOnlyDeltaGameThreadMs)
		{
			InOutReport.PrimaryCostBucket = TEXT("Shadow");
		}
		else if (InOutReport.bHasActiveClothSim &&
			(InOutReport.ClothSimOnlyDeltaGameThreadMs >= FMath::Max(1.0f, InOutReport.AddedGameThreadMs * 0.45f) ||
			 (!InOutReport.bUsedHardwareRhi && InOutReport.ClothSimOnlyDeltaFrameMs >= FMath::Max(1.0f, InOutReport.AddedFrameMs * 0.45f))))
		{
			InOutReport.PrimaryCostBucket = TEXT("ChaosClothCpu");
		}
		else if (InOutReport.AddedGameThreadMs > InOutReport.AddedGpuMs && InOutReport.AddedGameThreadMs >= 1.5f)
		{
			InOutReport.PrimaryCostBucket = TEXT("GameThreadHelper");
		}
		else
		{
			InOutReport.PrimaryCostBucket = TEXT("ShaderOrGeometry");
		}
	}

	float ComputePlayStepSeconds(float GameThreadMs, float RenderThreadMs, float GpuMs, float RhiThreadMs)
	{
		return FMath::Clamp(FMath::Max(FMath::Max3(GameThreadMs, RenderThreadMs, GpuMs), RhiThreadMs) * 0.001f, 1.0f / 60.0f, 0.1f);
	}

	bool IsOffFrustumMeasurementUnsteady(float EquippedMs, float HiddenBeforeMs, float HiddenAfterMs, float LimitMs)
	{
		const float Limit = (LimitMs > 0.0f) ? LimitMs : 3.0f;
		const float AddedLow = EquippedMs - FMath::Max(HiddenBeforeMs, HiddenAfterMs);
		const float AddedHigh = EquippedMs - FMath::Min(HiddenBeforeMs, HiddenAfterMs);
		// Under 1 ms of disagreement is ordinary noise around a borderline cost.
		return (AddedLow <= Limit && AddedHigh > Limit && AddedHigh - AddedLow > 1.0f) || AddedHigh < -Limit;
	}

	bool EvaluateOffFrustumCost(const FComponentPerfDeltaConfig& Config, FComponentPerfDeltaReport& InOutReport)
	{
		if (!InOutReport.bOffFrustumProbeValid)
		{
			InOutReport.OffFrustumCostBucket = TEXT("NotMeasured");
			return false;
		}
		const float Added = FMath::Max3(InOutReport.OffFrustumAddedFrameMs, InOutReport.OffFrustumAddedGpuMs, InOutReport.OffFrustumAddedGameThreadMs);
		if (Added < 0.5f)
		{
			InOutReport.OffFrustumCostBucket = TEXT("Negligible");
		}
		else
		{
			// Name the single switch that removes the most time, as long as it explains a real share of the cost.
			const float ClothMs = FMath::Max(InOutReport.OffFrustumClothSimDeltaGameThreadMs, InOutReport.OffFrustumClothSimDeltaGpuMs);
			const float RtMs = InOutReport.OffFrustumRayTracingDeltaGpuMs;
			const float ShadowMs = InOutReport.OffFrustumShadowDeltaGpuMs;
			const float BestMs = FMath::Max3(ClothMs, RtMs, ShadowMs);
			if (BestMs >= FMath::Max(0.5f, Added * 0.35f))
			{
				InOutReport.OffFrustumCostBucket = (BestMs == ClothMs) ? TEXT("ClothSim") : ((BestMs == RtMs) ? TEXT("RayTracing") : TEXT("Shadow"));
			}
			else
			{
				InOutReport.OffFrustumCostBucket = (InOutReport.OffFrustumAddedGameThreadMs >= InOutReport.OffFrustumAddedGpuMs)
					? TEXT("OtherGameThread") : TEXT("OtherGpu");
			}
		}
		return Config.MaxAllowedOffFrustumAddedMs > 0.0f && Added > Config.MaxAllowedOffFrustumAddedMs;
	}

	FComponentPerfDeltaReport RunComponentVisibilityPerformanceDeltaOptics(
		UPrimitiveComponent* TargetComponent,
		const FComponentPerfDeltaConfig& Config)
	{
		using namespace PerfOpticsInternal;

		FComponentPerfDeltaReport Report;
		auto SerializeCompPerfJson = [](FComponentPerfDeltaReport& Rep)
		{
			TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
			Root->SetBoolField(TEXT("passed"), Rep.bPassed);
			Root->SetBoolField(TEXT("used_hardware_rhi"), Rep.bUsedHardwareRhi);
			Root->SetStringField(TEXT("execution_mode"), Rep.ExecutionMode);
			Root->SetStringField(TEXT("target_component"), Rep.TargetComponentName);
			Root->SetStringField(TEXT("owner_actor"), Rep.OwnerActorName);
			Root->SetStringField(TEXT("failure_code"), Rep.FailureCode);
			TArray<TSharedPtr<FJsonValue>> CodesArr;
			for (const FString& C : Rep.FailureCodes) CodesArr.Add(MakeShared<FJsonValueString>(C));
			Root->SetArrayField(TEXT("failure_codes"), CodesArr);
			Root->SetNumberField(TEXT("visible_median_frame_ms"), Rep.VisibleMedianFrameMs);
			Root->SetNumberField(TEXT("visible_median_fps"), Rep.VisibleMedianFps);
			Root->SetNumberField(TEXT("visible_median_gpu_ms"), Rep.VisibleMedianGpuMs);
			Root->SetNumberField(TEXT("visible_median_game_thread_ms"), Rep.VisibleMedianGameThreadMs);
			Root->SetNumberField(TEXT("visible_median_step_ms"), Rep.VisibleMedianStepMs);
			Root->SetNumberField(TEXT("visible_median_render_thread_ms"), Rep.VisibleMedianRenderThreadMs);
			Root->SetNumberField(TEXT("visible_draw_calls"), Rep.VisibleDrawCalls);
			Root->SetNumberField(TEXT("visible_primitives"), Rep.VisiblePrimitives);
			Root->SetNumberField(TEXT("hidden_median_frame_ms"), Rep.HiddenMedianFrameMs);
			Root->SetNumberField(TEXT("hidden_median_fps"), Rep.HiddenMedianFps);
			Root->SetNumberField(TEXT("hidden_median_gpu_ms"), Rep.HiddenMedianGpuMs);
			Root->SetNumberField(TEXT("hidden_median_game_thread_ms"), Rep.HiddenMedianGameThreadMs);
			Root->SetNumberField(TEXT("hidden_median_render_thread_ms"), Rep.HiddenMedianRenderThreadMs);
			Root->SetNumberField(TEXT("hidden_draw_calls"), Rep.HiddenDrawCalls);
			Root->SetNumberField(TEXT("hidden_primitives"), Rep.HiddenPrimitives);
			Root->SetNumberField(TEXT("added_frame_ms"), Rep.AddedFrameMs);
			Root->SetNumberField(TEXT("added_gpu_ms"), Rep.AddedGpuMs);
			Root->SetNumberField(TEXT("added_game_thread_ms"), Rep.AddedGameThreadMs);
			Root->SetNumberField(TEXT("added_render_thread_ms"), Rep.AddedRenderThreadMs);
			Root->SetNumberField(TEXT("fps_drop_from_hidden"), Rep.FpsDropFromHidden);
			Root->SetNumberField(TEXT("added_draw_calls"), Rep.AddedDrawCalls);
			Root->SetNumberField(TEXT("added_primitives"), Rep.AddedPrimitives);
			Root->SetBoolField(TEXT("has_mesh_deformer"), Rep.bHasMeshDeformer);
			Root->SetBoolField(TEXT("has_active_cloth_sim"), Rep.bHasActiveClothSim);
			Root->SetNumberField(TEXT("deformer_only_delta_frame_ms"), Rep.DeformerOnlyDeltaFrameMs);
			Root->SetNumberField(TEXT("deformer_only_delta_gpu_ms"), Rep.DeformerOnlyDeltaGpuMs);
			Root->SetNumberField(TEXT("cloth_sim_only_delta_frame_ms"), Rep.ClothSimOnlyDeltaFrameMs);
			Root->SetNumberField(TEXT("cloth_sim_only_delta_game_thread_ms"), Rep.ClothSimOnlyDeltaGameThreadMs);
			Root->SetNumberField(TEXT("cloth_sim_only_delta_gpu_ms"), Rep.ClothSimOnlyDeltaGpuMs);
			Root->SetBoolField(TEXT("measured_ray_tracing_only"), Rep.bMeasuredRayTracingOnly);
			Root->SetNumberField(TEXT("ray_tracing_only_delta_frame_ms"), Rep.RayTracingOnlyDeltaFrameMs);
			Root->SetNumberField(TEXT("ray_tracing_only_delta_gpu_ms"), Rep.RayTracingOnlyDeltaGpuMs);
			Root->SetBoolField(TEXT("measured_shadow_only"), Rep.bMeasuredShadowOnly);
			Root->SetNumberField(TEXT("shadow_only_delta_frame_ms"), Rep.ShadowOnlyDeltaFrameMs);
			Root->SetNumberField(TEXT("shadow_only_delta_gpu_ms"), Rep.ShadowOnlyDeltaGpuMs);
			Root->SetBoolField(TEXT("stepped_target_outside_pie"), Rep.bSteppedTargetOutsidePie);
			Root->SetBoolField(TEXT("off_frustum_probe_valid"), Rep.bOffFrustumProbeValid);
			Root->SetStringField(TEXT("off_frustum_note"), Rep.OffFrustumNote);
			Root->SetNumberField(TEXT("off_frustum_equipped_median_frame_ms"), Rep.OffFrustumEquippedMedianFrameMs);
			Root->SetNumberField(TEXT("off_frustum_equipped_median_step_ms"), Rep.OffFrustumEquippedMedianStepMs);
			Root->SetNumberField(TEXT("off_frustum_hidden_median_frame_ms"), Rep.OffFrustumHiddenMedianFrameMs);
			Root->SetNumberField(TEXT("off_frustum_added_frame_ms"), Rep.OffFrustumAddedFrameMs);
			Root->SetNumberField(TEXT("off_frustum_added_gpu_ms"), Rep.OffFrustumAddedGpuMs);
			Root->SetNumberField(TEXT("off_frustum_added_game_thread_ms"), Rep.OffFrustumAddedGameThreadMs);
			Root->SetNumberField(TEXT("off_frustum_cloth_sim_delta_game_thread_ms"), Rep.OffFrustumClothSimDeltaGameThreadMs);
			Root->SetNumberField(TEXT("off_frustum_cloth_sim_delta_gpu_ms"), Rep.OffFrustumClothSimDeltaGpuMs);
			Root->SetNumberField(TEXT("off_frustum_ray_tracing_delta_gpu_ms"), Rep.OffFrustumRayTracingDeltaGpuMs);
			Root->SetNumberField(TEXT("off_frustum_shadow_delta_gpu_ms"), Rep.OffFrustumShadowDeltaGpuMs);
			Root->SetStringField(TEXT("off_frustum_cost_bucket"), Rep.OffFrustumCostBucket);
			Root->SetNumberField(TEXT("added_scene_extension_or_skin_cache_gpu_ms"), Rep.AddedSceneExtensionOrSkinCacheGpuMs);
			Root->SetNumberField(TEXT("profile_gpu_sample_count"), Rep.ProfileGpuSampleCount);
			Root->SetStringField(TEXT("primary_cost_bucket"), Rep.PrimaryCostBucket);
			TArray<TSharedPtr<FJsonValue>> PassArr;
			for (const FPerfPassDeltaEntry& PD : Rep.TopAddedGpuPasses)
			{
				TSharedRef<FJsonObject> PO = MakeShared<FJsonObject>();
				PO->SetStringField(TEXT("event_name"), PD.EventName);
				PO->SetStringField(TEXT("full_path"), PD.FullPath);
				PO->SetStringField(TEXT("queue"), PD.Queue);
				PO->SetNumberField(TEXT("hidden_self_ms"), PD.BaselineSelfMs);
				PO->SetNumberField(TEXT("visible_self_ms"), PD.CurrentSelfMs);
				PO->SetNumberField(TEXT("added_self_ms"), PD.DeltaSelfMs);
				PO->SetNumberField(TEXT("added_inclusive_ms"), PD.DeltaInclusiveMs);
				PassArr.Add(MakeShared<FJsonValueObject>(PO));
			}
			Root->SetArrayField(TEXT("top_added_gpu_passes"), PassArr);
			Rep.SummaryJson.Reset();
			const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Rep.SummaryJson);
			FJsonSerializer::Serialize(Root, Writer);
		};

		auto FailComp = [&](const TCHAR* Code, const FString& Msg) -> FComponentPerfDeltaReport
		{
			Report.bPassed = false;
			Report.FailureCode = Code;
			Report.FailureCodes.AddUnique(Code);
			Report.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — ComponentPerfDelta] FAIL (%s): %s"), Code, *Msg);
			SerializeCompPerfJson(Report);
			return Report;
		};

		if (!IsValid(TargetComponent) || TargetComponent->IsTemplate() || !TargetComponent->IsRegistered())
		{
			return FailComp(TEXT("PERF_COMPONENT_INVALID_TARGET"), TEXT("TargetComponent must be a live registered UPrimitiveComponent."));
		}
		UWorld* World = TargetComponent->GetWorld();
		if (!IsValid(World))
		{
			return FailComp(TEXT("PERF_COMPONENT_INVALID_TARGET"), TEXT("TargetComponent does not belong to a valid UWorld."));
		}

		Report.TargetComponentName = TargetComponent->GetName();
		Report.OwnerActorName = TargetComponent->GetOwner() ? TargetComponent->GetOwner()->GetName() : TEXT("None");
		const bool bHardwareRhi = !GUsingNullRHI && (GDynamicRHI != nullptr) && FApp::CanEverRender();
		Report.bUsedHardwareRhi = bHardwareRhi;

		const int32 WarmupFrames = FMath::Clamp(Config.WarmupFrames, 0, 24);
		const int32 SampleFrames = FMath::Clamp(Config.SampleFrames, 2, 60);

		// Build execution camera context; auto-frame TargetComponent when caller did not specify an explicit camera
		// so headless -RenderOffscreen runs actually render the target garment/actor inside the frustum!
		FPerfOpticsConfig ExecCfg;
		ExecCfg.bHasExplicitCamera = Config.bHasExplicitCamera;
		ExecCfg.CameraLocation = Config.CameraLocation;
		ExecCfg.CameraRotation = Config.CameraRotation;
		ExecCfg.CameraFovDeg = Config.CameraFovDeg;
		if (!ExecCfg.bHasExplicitCamera)
		{
			const FBox TargetBox = TargetComponent->Bounds.GetBox();
			if (TargetBox.IsValid && TargetBox.GetSize().Size() > 1.0)
			{
				const FVector Ctr = TargetBox.GetCenter();
				const double Span = FMath::Max(TargetBox.GetSize().GetMax(), 40.0);
				const FVector FwdDir = TargetComponent->GetOwner()
					? (TargetComponent->GetOwner()->GetActorForwardVector() + TargetComponent->GetOwner()->GetActorRightVector()).GetSafeNormal()
					: (TargetComponent->GetForwardVector() + TargetComponent->GetRightVector()).GetSafeNormal();
				const FVector CamDir = FwdDir.IsNearlyZero() ? FVector::RightVector : FwdDir.GetSafeNormal();
				const double Dist = Span * 1.65;
				ExecCfg.bHasExplicitCamera = true;
				ExecCfg.CameraLocation = Ctr + CamDir * Dist + FVector(0.0, 0.0, Span * 0.08);
				ExecCfg.CameraRotation = (Ctr - ExecCfg.CameraLocation).Rotation();
				ExecCfg.CameraFovDeg = 45.0f;
			}
		}

		FScopedIntCVarOverrides ScopedPerfCVars(/*bInFlushBeforeAndAfter=*/false);
#if WITH_EDITOR
		bool bSavedThrottleBg = false;
		bool bOverrodeThrottleBg = false;
#endif
		if (Config.bOverrideBackgroundThrottleAndVsync)
		{
			ScopedPerfCVars.OverrideIntIfNotEqual(TEXT("r.VSync"), 0);
			ScopedPerfCVars.OverrideIntIfNotEqual(TEXT("r.VSyncEditor"), 0);
			if (GetCVarFloatOrDefault(TEXT("t.MaxFPS"), 0.0f) > 0.0f)
			{
				ScopedPerfCVars.OverrideFloatIfNotEqual(TEXT("t.MaxFPS"), 0.0f);
			}
#if WITH_EDITOR
			if (UEditorPerformanceSettings* PerfSettings = GetMutableDefault<UEditorPerformanceSettings>())
			{
				bSavedThrottleBg = (PerfSettings->bThrottleCPUWhenNotForeground != 0);
				if (bSavedThrottleBg)
				{
					PerfSettings->bThrottleCPUWhenNotForeground = false;
					bOverrodeThrottleBg = true;
				}
			}
#endif
		}

		FResolvedCameraAndViewport Ctx = ResolveExecutionContext(World, ExecCfg, bHardwareRhi);
		Report.ExecutionMode = Ctx.ExecutionMode;

#if WITH_EDITOR
		bool bRestoredEditorCam = false;
		FVector SavedEditorCamLoc = FVector::ZeroVector;
		FRotator SavedEditorCamRot = FRotator::ZeroRotator;
		float SavedEditorCamFov = 90.0f;
		if (ExecCfg.bHasExplicitCamera && Ctx.EditorViewportClient != nullptr && GEditor != nullptr &&
			GEditor->GetLevelViewportClients().Contains(Ctx.EditorViewportClient))
		{
			SavedEditorCamLoc = Ctx.EditorViewportClient->GetViewLocation();
			SavedEditorCamRot = Ctx.EditorViewportClient->GetViewRotation();
			SavedEditorCamFov = Ctx.EditorViewportClient->ViewFOV;
			Ctx.EditorViewportClient->SetViewLocation(Ctx.CamLoc);
			Ctx.EditorViewportClient->SetViewRotation(Ctx.CamRot);
			Ctx.EditorViewportClient->ViewFOV = Ctx.FovDeg;
			bRestoredEditorCam = true;
		}
#endif

		const bool bRayTracingEnabled =
			(GetCVarIntOrDefault(TEXT("r.RayTracing"), 0) != 0) &&
			(GetCVarIntOrDefault(TEXT("r.RayTracing.Enable"), 1) != 0);

		TStrongObjectPtr<UTextureRenderTarget2D> HeadlessRT;
		TStrongObjectPtr<USceneCaptureComponent2D> HeadlessCaptureComp;
		if (bHardwareRhi && Ctx.ResolveLiveViewport() == nullptr && World->Scene != nullptr)
		{
			HeadlessRT.Reset(NewObject<UTextureRenderTarget2D>(GetTransientPackage(), NAME_None, RF_Transient));
			HeadlessRT->RenderTargetFormat = ETextureRenderTargetFormat::RTF_RGBA16f;
			HeadlessRT->ClearColor = FLinearColor::Black;
			HeadlessRT->bAutoGenerateMips = false;
			HeadlessRT->InitAutoFormat(FMath::Clamp(Ctx.ViewportResolution.X, 256, 7680), FMath::Clamp(Ctx.ViewportResolution.Y, 256, 4320));
			HeadlessRT->UpdateResourceImmediate(true);

			HeadlessCaptureComp.Reset(NewObject<USceneCaptureComponent2D>(World, NAME_None, RF_Transient));
			HeadlessCaptureComp->ProjectionType = ECameraProjectionMode::Perspective;
			HeadlessCaptureComp->FOVAngle = Ctx.FovDeg;
			HeadlessCaptureComp->CaptureSource = ESceneCaptureSource::SCS_FinalToneCurveHDR;
			HeadlessCaptureComp->bCaptureEveryFrame = false;
			HeadlessCaptureComp->bCaptureOnMovement = false;
			HeadlessCaptureComp->bAlwaysPersistRenderingState = true;
			HeadlessCaptureComp->bUseRayTracingIfEnabled = bRayTracingEnabled;
			HeadlessCaptureComp->TextureTarget = HeadlessRT.Get();
			HeadlessCaptureComp->ShowFlags = FEngineShowFlags(ESFIM_Game);
			ApplyViewMode(VMI_Lit, /*bPerspective=*/true, HeadlessCaptureComp->ShowFlags);
			HeadlessCaptureComp->ShowFlags.SetMotionBlur(false);
			HeadlessCaptureComp->PostProcessBlendWeight = 1.0f;
			HeadlessCaptureComp->PostProcessSettings.bOverride_DynamicGlobalIlluminationMethod = true;
			HeadlessCaptureComp->PostProcessSettings.DynamicGlobalIlluminationMethod =
				static_cast<EDynamicGlobalIlluminationMethod::Type>(FMath::Clamp(GetCVarIntOrDefault(TEXT("r.DynamicGlobalIlluminationMethod"), 1), 0, 3));
			HeadlessCaptureComp->PostProcessSettings.bOverride_ReflectionMethod = true;
			HeadlessCaptureComp->PostProcessSettings.ReflectionMethod =
				static_cast<EReflectionMethod::Type>(FMath::Clamp(GetCVarIntOrDefault(TEXT("r.ReflectionMethod"), 1), 0, 2));
			HeadlessCaptureComp->RegisterComponentWithWorld(World);
			HeadlessCaptureComp->SetWorldLocationAndRotation(Ctx.CamLoc, Ctx.CamRot);
		}

		// Snapshot TargetComponent's initial visibility, tick, cloth, and deformer state so ON_SCOPE_EXIT restores everything!
		TWeakObjectPtr<UWorld> WeakWorld(World);
		TWeakObjectPtr<UPrimitiveComponent> WeakTarget(TargetComponent);
		USkinnedMeshComponent* TargetSkinned = Cast<USkinnedMeshComponent>(TargetComponent);
		USkeletalMeshComponent* TargetSkel = Cast<USkeletalMeshComponent>(TargetComponent);
		const bool bTargetIsChaosCloth = IsChaosClothComponent(TargetComponent);
		const bool bInitVisibleFlag = TargetComponent->GetVisibleFlag();
		const bool bInitHiddenInGame = (TargetComponent->bHiddenInGame != 0);
		const bool bInitTickEnabled = TargetComponent->IsComponentTickEnabled();
		const bool bInitVisibleInRayTracing = (TargetComponent->bVisibleInRayTracing != 0);
		const bool bInitCastShadow = (TargetComponent->CastShadow != 0);

		// Outside play the world does not tick, so tick the target by hand or its simulation reads 0 ms. The guard must be
		// declared before the state-restoring scope exit below so it unwinds after it.
		const bool bStepTarget = Config.bStepTargetOutsidePie && !Ctx.bIsPieWorld && (TargetSkel != nullptr || bTargetIsChaosCloth);
		// Off screen, UE keeps ticking a skeletal mesh only on the AlwaysTick options. Read before the guard overrides it.
		const bool bTicksWhileOffscreen = (TargetSkel == nullptr) ||
			(TargetSkel->VisibilityBasedAnimTickOption == EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones ||
			 TargetSkel->VisibilityBasedAnimTickOption == EVisibilityBasedAnimTickOption::AlwaysTickPose);
		FScopedSkeletalAuditGuard StepGuard;
		if (bStepTarget)
		{
			if (TargetSkel != nullptr)
			{
				FSkeletalAuditGuardOptions StepOpts;
				StepOpts.bEnableEditorAnimation = true;
				StepOpts.bEnableEditorCloth = true;
				StepOpts.bCreateTempClothActorsIfNeeded = true;
				StepOpts.bRecreateClothOnRestore = true;
				StepGuard.Attach(TargetSkel, StepOpts);
			}
			Ctx.WeakStepTarget = TargetComponent;
			Ctx.bStepTargetNow = true;
			Report.bSteppedTargetOutsidePie = true;
		}
		bool bChangedChaosSimInEditor = false;
		if (bStepTarget && bTargetIsChaosCloth)
		{
			const FBoolProperty* SimProp = FindFProperty<FBoolProperty>(TargetComponent->GetClass(), TEXT("bSimulateInEditor"));
			if (SimProp && !SimProp->GetPropertyValue_InContainer(TargetComponent))
			{
				bChangedChaosSimInEditor = InvokeOneBoolArgVoidUFunction(TargetComponent, TEXT("SetSimulateInEditor"), true);
			}
		}
		bool bInitClothSuspended = false;
		if (TargetSkel != nullptr)
		{
			bInitClothSuspended = TargetSkel->IsClothingSimulationSuspended();
			Report.bHasActiveClothSim = (!TargetSkel->bDisableClothSimulation && TargetSkel->GetClothingSimulationInteractor() != nullptr);
		}
		else if (bTargetIsChaosCloth)
		{
			InvokeZeroArgBoolUFunction(TargetComponent, TEXT("IsSimulationSuspended"), bInitClothSuspended);
			Report.bHasActiveClothSim = true;
		}

		const FBoolProperty* SetDeformerProp = FindFProperty<FBoolProperty>(USkinnedMeshComponent::StaticClass(), TEXT("bSetMeshDeformer"));
		const FBoolProperty* AlwaysUseProp = FindFProperty<FBoolProperty>(USkinnedMeshComponent::StaticClass(), TEXT("bAlwaysUseMeshDeformer"));
		const FObjectPropertyBase* DeformerObjProp = FindFProperty<FObjectPropertyBase>(USkinnedMeshComponent::StaticClass(), TEXT("MeshDeformer"));
		const FObjectPropertyBase* SettingsObjProp = FindFProperty<FObjectPropertyBase>(USkinnedMeshComponent::StaticClass(), TEXT("MeshDeformerInstanceSettings"));
		FSavedDeformerState SavedDeformer;
		if (TargetSkinned != nullptr)
		{
			SavedDeformer.Comp = TargetSkinned;
			SavedDeformer.SavedDeformer = TargetSkinned->GetComponentMeshDeformer();
			SavedDeformer.bSavedSetMeshDeformer = SetDeformerProp ? SetDeformerProp->GetPropertyValue_InContainer(TargetSkinned) : SavedDeformer.SavedDeformer.IsValid();
			SavedDeformer.bSavedAlwaysUseMeshDeformer = AlwaysUseProp ? AlwaysUseProp->GetPropertyValue_InContainer(TargetSkinned) : TargetSkinned->GetAlwaysUseMeshDeformer();
			SavedDeformer.SavedOriginalSettings.Reset(TargetSkinned->GetMeshDeformerInstanceSettings());
			Report.bHasMeshDeformer = (SavedDeformer.SavedDeformer.IsValid() || HasValidActiveMeshDeformer(TargetSkinned, World->IsGameWorld()));
		}

		auto RestoreDeformer = [&]()
		{
			if (USkinnedMeshComponent* Sk = SavedDeformer.Comp.Get())
			{
				if (SetDeformerProp && AlwaysUseProp && DeformerObjProp && SettingsObjProp)
				{
					AlwaysUseProp->SetPropertyValue_InContainer(Sk, SavedDeformer.bSavedAlwaysUseMeshDeformer);
					SetDeformerProp->SetPropertyValue_InContainer(Sk, SavedDeformer.bSavedSetMeshDeformer);
					DeformerObjProp->SetObjectPropertyValue_InContainer(Sk, SavedDeformer.SavedDeformer.Get());
					SettingsObjProp->SetObjectPropertyValue_InContainer(Sk, SavedDeformer.SavedOriginalSettings.Get());
					if (Sk->IsRegistered()) Sk->ReregisterComponent();
					else Sk->MarkRenderStateDirty();
				}
				else
				{
					Sk->SetAlwaysUseMeshDeformer(SavedDeformer.bSavedAlwaysUseMeshDeformer);
					if (SavedDeformer.bSavedSetMeshDeformer) Sk->SetMeshDeformer(SavedDeformer.SavedDeformer.Get());
					else Sk->UnsetMeshDeformer();
				}
			}
		};

		auto SetClothSuspended = [&](bool bSuspend)
		{
			if (UPrimitiveComponent* T = WeakTarget.Get(); IsValid(T))
			{
				if (USkeletalMeshComponent* Sk = Cast<USkeletalMeshComponent>(T))
				{
					if (bSuspend) Sk->SuspendClothingSimulation();
					else Sk->ResumeClothingSimulation();
				}
				else if (bTargetIsChaosCloth)
				{
					InvokeZeroArgVoidUFunction(T, bSuspend ? TEXT("SuspendSimulation") : TEXT("ResumeSimulation"));
				}
			}
		};

		const bool bBracketOuterEngineLoopFrame = bHardwareRhi && !IsRunningCommandlet();
		if (bBracketOuterEngineLoopFrame)
		{
			ENQUEUE_RENDER_COMMAND(ADOPerfCompCloseEnclosingFrame)(
				[](FRHICommandListImmediate& RHICmdList)
				{
					FCoreDelegates::OnEndFrameRT.Broadcast();
					RHICmdList.EndFrame();
				});
			FlushRenderingCommands();
		}

		bool bModifiedDeformer = false;
		ON_SCOPE_EXIT
		{
			if (bModifiedDeformer)
			{
				RestoreDeformer();
			}
			if (UPrimitiveComponent* T = WeakTarget.Get(); IsValid(T))
			{
				T->SetVisibility(bInitVisibleFlag, /*bPropagateToChildren=*/false);
				T->SetHiddenInGame(bInitHiddenInGame, /*bPropagateToChildren=*/false);
				T->SetComponentTickEnabled(bInitTickEnabled);
				if ((T->bVisibleInRayTracing != 0) != bInitVisibleInRayTracing) T->SetVisibleInRayTracing(bInitVisibleInRayTracing);
				if ((T->CastShadow != 0) != bInitCastShadow) T->SetCastShadow(bInitCastShadow);
				SetClothSuspended(bInitClothSuspended);
				if (bChangedChaosSimInEditor) InvokeOneBoolArgVoidUFunction(T, TEXT("SetSimulateInEditor"), false);
			}
#if WITH_EDITOR
			if (bRestoredEditorCam && Ctx.EditorViewportClient != nullptr && GEditor != nullptr &&
				GEditor->GetLevelViewportClients().Contains(Ctx.EditorViewportClient))
			{
				Ctx.EditorViewportClient->SetViewLocation(SavedEditorCamLoc);
				Ctx.EditorViewportClient->SetViewRotation(SavedEditorCamRot);
				Ctx.EditorViewportClient->ViewFOV = SavedEditorCamFov;
			}
			if (bOverrodeThrottleBg)
			{
				if (UEditorPerformanceSettings* PerfSettings = GetMutableDefault<UEditorPerformanceSettings>())
				{
					PerfSettings->bThrottleCPUWhenNotForeground = bSavedThrottleBg;
				}
			}
#endif
			if (HeadlessCaptureComp.IsValid())
			{
				HeadlessCaptureComp->TextureTarget = nullptr;
				HeadlessCaptureComp->DestroyComponent();
			}
			if (HeadlessRT.IsValid())
			{
				HeadlessRT->ReleaseResource();
			}
			if (bBracketOuterEngineLoopFrame)
			{
				++GFrameCounter;
				const uint64 ReopenCounter = GFrameCounter;
				ENQUEUE_RENDER_COMMAND(ADOPerfCompReopenEnclosingFrame)(
					[ReopenCounter](FRHICommandListImmediate& RHICmdList)
					{
						GFrameCounterRenderThread = ReopenCounter;
						++GFrameNumberRenderThread;
						FCoreDelegates::OnBeginFrameRT.Broadcast();
					});
			}
			if (UWorld* W = WeakWorld.Get()) W->SendAllEndOfFrameUpdates();
			if (bHardwareRhi) FlushRenderingCommands();
		};

		// State A: Target Visible + Active
		if (!bInitVisibleFlag) TargetComponent->SetVisibility(true, false);
		if (bInitHiddenInGame) TargetComponent->SetHiddenInGame(false, false);
		if (!bInitTickEnabled) TargetComponent->SetComponentTickEnabled(true);
		if (bInitClothSuspended) SetClothSuspended(false);
		World->SendAllEndOfFrameUpdates();
		if (bHardwareRhi) FlushRenderingCommands();

		const FFrameTimingBatch VisBatch = RunTimingBatch(
			WeakWorld, Ctx, HeadlessCaptureComp.Get(), bHardwareRhi, WarmupFrames, SampleFrames);
		if (VisBatch.bWorldInvalidated || !WeakWorld.IsValid() || !WeakTarget.IsValid() || VisBatch.FrameMs.Num() == 0)
		{
			return FailComp(TEXT("PERF_COMPONENT_INVALID_TARGET"), TEXT("World or TargetComponent became invalid during Visible measurement."));
		}
		Report.VisibleMedianFrameMs = ComputePercentile(VisBatch.FrameMs, 0.50f);
		Report.VisibleMedianFps = (Report.VisibleMedianFrameMs > 1.0e-3f) ? (1000.0f / Report.VisibleMedianFrameMs) : 0.0f;
		Report.VisibleMedianGpuMs = ComputePercentile(VisBatch.GpuMs, 0.50f);
		Report.VisibleMedianGameThreadMs = ComputePercentile(VisBatch.GameThreadMs, 0.50f);
		Report.VisibleMedianStepMs = ComputePercentile(VisBatch.StepMs, 0.50f);
		Report.VisibleMedianRenderThreadMs = ComputePercentile(VisBatch.RenderThreadMs, 0.50f);
		Report.VisibleDrawCalls = VisBatch.LastDrawCalls;
		Report.VisiblePrimitives = VisBatch.LastPrimitives;

		TArray<FPerfGpuPassEntry> VisPasses;
#if WITH_PROFILEGPU
		const int32 DesiredProfileSamples = FMath::Clamp(Config.ProfileGpuPassSamples, 1, 5);
		if (bHardwareRhi)
		{
			TArray<TArray<FPerfGpuPassEntry>> VisSampleTrees;
			VisSampleTrees.Reserve(DesiredProfileSamples);
			for (int32 ps = 0; ps < DesiredProfileSamples; ++ps)
			{
				FString VisProfJson;
				if (CaptureProfileGpuJsonForOneFrame(WeakWorld, Ctx, HeadlessCaptureComp.Get(), VisProfJson))
				{
					float DummyTotal = 0.0f;
					TArray<FPerfGpuPassEntry> FramePasses;
					// MaxTopPasses = 0 (untruncated) so every active pass has exact self-time with zero floor bias!
					if (ParseProfileGpuJsonTree(VisProfJson, DummyTotal, FramePasses, /*MaxTopPasses=*/0, nullptr))
					{
						VisSampleTrees.Add(MoveTemp(FramePasses));
					}
				}
			}
			AggregateProfileGpuPassSamplesMedian(VisSampleTrees, VisPasses);
			Report.ProfileGpuSampleCount = VisSampleTrees.Num();
		}
#endif

		// State B: Target Hidden + Cloth Suspended + Tick Disabled
		if (UPrimitiveComponent* T = WeakTarget.Get(); IsValid(T))
		{
			T->SetVisibility(false, false);
			T->SetHiddenInGame(true, false);
			T->SetComponentTickEnabled(false);
			SetClothSuspended(true);
		}
		if (UWorld* W = WeakWorld.Get()) W->SendAllEndOfFrameUpdates();
		if (bHardwareRhi) FlushRenderingCommands();

		const FFrameTimingBatch HidBatch = RunTimingBatch(
			WeakWorld, Ctx, HeadlessCaptureComp.Get(), bHardwareRhi, WarmupFrames, SampleFrames);
		if (HidBatch.bWorldInvalidated || !WeakWorld.IsValid() || !WeakTarget.IsValid() || HidBatch.FrameMs.Num() == 0)
		{
			return FailComp(TEXT("PERF_COMPONENT_INVALID_TARGET"), TEXT("World or TargetComponent became invalid during Hidden measurement."));
		}
		Report.HiddenMedianFrameMs = ComputePercentile(HidBatch.FrameMs, 0.50f);
		Report.HiddenMedianFps = (Report.HiddenMedianFrameMs > 1.0e-3f) ? (1000.0f / Report.HiddenMedianFrameMs) : 0.0f;
		Report.HiddenMedianGpuMs = ComputePercentile(HidBatch.GpuMs, 0.50f);
		Report.HiddenMedianGameThreadMs = ComputePercentile(HidBatch.GameThreadMs, 0.50f);
		Report.HiddenMedianRenderThreadMs = ComputePercentile(HidBatch.RenderThreadMs, 0.50f);
		Report.HiddenDrawCalls = HidBatch.LastDrawCalls;
		Report.HiddenPrimitives = HidBatch.LastPrimitives;

		TArray<FPerfGpuPassEntry> HidPasses;
#if WITH_PROFILEGPU
		if (bHardwareRhi)
		{
			TArray<TArray<FPerfGpuPassEntry>> HidSampleTrees;
			HidSampleTrees.Reserve(DesiredProfileSamples);
			for (int32 ps = 0; ps < DesiredProfileSamples; ++ps)
			{
				FString HidProfJson;
				if (CaptureProfileGpuJsonForOneFrame(WeakWorld, Ctx, HeadlessCaptureComp.Get(), HidProfJson))
				{
					float DummyTotal = 0.0f;
					TArray<FPerfGpuPassEntry> FramePasses;
					if (ParseProfileGpuJsonTree(HidProfJson, DummyTotal, FramePasses, /*MaxTopPasses=*/0, nullptr))
					{
						HidSampleTrees.Add(MoveTemp(FramePasses));
					}
				}
			}
			AggregateProfileGpuPassSamplesMedian(HidSampleTrees, HidPasses);
			if (Report.ProfileGpuSampleCount > 0)
			{
				Report.ProfileGpuSampleCount = FMath::Min(Report.ProfileGpuSampleCount, HidSampleTrees.Num());
			}
		}
#endif

		// Restore Target Visible + Active before sub-bucket isolation
		if (UPrimitiveComponent* T = WeakTarget.Get(); IsValid(T))
		{
			T->SetVisibility(true, false);
			T->SetHiddenInGame(false, false);
			T->SetComponentTickEnabled(true);
			SetClothSuspended(false);
		}
		if (UWorld* W = WeakWorld.Get()) W->SendAllEndOfFrameUpdates();
		if (bHardwareRhi) FlushRenderingCommands();

		// Sub-bucket C1: MeshDeformer OFF only (mesh stays visible & cloth stays simulating)
		const int32 SubWarm = FMath::Clamp(WarmupFrames, 1, 4);
		const int32 SubSamp = FMath::Clamp(SampleFrames / 2, 3, 12);
		if (Config.bIsolateDeformerAndClothSubBuckets && Report.bHasMeshDeformer && SavedDeformer.Comp.IsValid())
		{
			if (USkinnedMeshComponent* Sk = SavedDeformer.Comp.Get())
			{
				if (AlwaysUseProp) AlwaysUseProp->SetPropertyValue_InContainer(Sk, false);
				Sk->SetMeshDeformer(nullptr);
				bModifiedDeformer = true;
			}
			if (UWorld* W = WeakWorld.Get()) W->SendAllEndOfFrameUpdates();
			if (bHardwareRhi) FlushRenderingCommands();

			const FFrameTimingBatch NoDefBatch = RunTimingBatch(
				WeakWorld, Ctx, HeadlessCaptureComp.Get(), bHardwareRhi, SubWarm, SubSamp);
			if (!NoDefBatch.bWorldInvalidated && NoDefBatch.FrameMs.Num() > 0)
			{
				Report.DeformerOnlyDeltaFrameMs = Report.VisibleMedianFrameMs - ComputePercentile(NoDefBatch.FrameMs, 0.50f);
				Report.DeformerOnlyDeltaGpuMs = Report.VisibleMedianGpuMs - ComputePercentile(NoDefBatch.GpuMs, 0.50f);
			}
			RestoreDeformer();
			bModifiedDeformer = false;
			if (UWorld* W = WeakWorld.Get()) W->SendAllEndOfFrameUpdates();
			if (bHardwareRhi) FlushRenderingCommands();
		}

		// Sub-bucket C2: ChaosCloth Simulation Suspended only (mesh stays visible & deformer stays active)
		if (Config.bIsolateDeformerAndClothSubBuckets && Report.bHasActiveClothSim && WeakTarget.IsValid())
		{
			SetClothSuspended(true);
			if (UWorld* W = WeakWorld.Get()) W->SendAllEndOfFrameUpdates();
			if (bHardwareRhi) FlushRenderingCommands();

			const FFrameTimingBatch NoClothBatch = RunTimingBatch(
				WeakWorld, Ctx, HeadlessCaptureComp.Get(), bHardwareRhi, SubWarm, SubSamp);
			if (!NoClothBatch.bWorldInvalidated && NoClothBatch.FrameMs.Num() > 0)
			{
				Report.ClothSimOnlyDeltaFrameMs = Report.VisibleMedianFrameMs - ComputePercentile(NoClothBatch.FrameMs, 0.50f);
				Report.ClothSimOnlyDeltaGameThreadMs = Report.VisibleMedianGameThreadMs - ComputePercentile(NoClothBatch.GameThreadMs, 0.50f);
				Report.ClothSimOnlyDeltaGpuMs = Report.VisibleMedianGpuMs - ComputePercentile(NoClothBatch.GpuMs, 0.50f);
			}
			SetClothSuspended(false);
		}

		auto FlushTargetState = [&]()
		{
			if (UWorld* W = WeakWorld.Get()) W->SendAllEndOfFrameUpdates();
			if (bHardwareRhi) FlushRenderingCommands();
		};
		float LastSubStepMs = 0.0f;
		auto RunSubBatch = [&](int32 Warm, int32 Samp, float& OutFrameMs, float& OutGpuMs, float& OutGtMs) -> bool
		{
			const FFrameTimingBatch B = RunTimingBatch(WeakWorld, Ctx, HeadlessCaptureComp.Get(), bHardwareRhi, Warm, Samp);
			if (B.bWorldInvalidated || B.FrameMs.Num() == 0 || !WeakTarget.IsValid()) return false;
			OutFrameMs = ComputePercentile(B.FrameMs, 0.50f);
			OutGpuMs = ComputePercentile(B.GpuMs, 0.50f);
			OutGtMs = ComputePercentile(B.GameThreadMs, 0.50f);
			LastSubStepMs = ComputePercentile(B.StepMs, 0.50f);
			return true;
		};
		auto SetRayTraced = [&](bool bOn)
		{
			if (UPrimitiveComponent* T = WeakTarget.Get(); IsValid(T)) T->SetVisibleInRayTracing(bOn);
			FlushTargetState();
		};
		auto SetShadowed = [&](bool bOn)
		{
			if (UPrimitiveComponent* T = WeakTarget.Get(); IsValid(T)) T->SetCastShadow(bOn);
			FlushTargetState();
		};
		const bool bTestRayTracing = Config.bIsolateRayTracingAndShadowSubBuckets && bHardwareRhi && bRayTracingEnabled && bInitVisibleInRayTracing;
		const bool bTestShadow = Config.bIsolateRayTracingAndShadowSubBuckets && bHardwareRhi && bInitCastShadow;
		float SubFrameMs = 0.0f;
		float SubGpuMs = 0.0f;
		float SubGtMs = 0.0f;

		// Sub-bucket C3: ray tracing visibility OFF only
		if (bTestRayTracing && WeakTarget.IsValid())
		{
			SetRayTraced(false);
			if (RunSubBatch(SubWarm, SubSamp, SubFrameMs, SubGpuMs, SubGtMs))
			{
				Report.bMeasuredRayTracingOnly = true;
				Report.RayTracingOnlyDeltaFrameMs = Report.VisibleMedianFrameMs - SubFrameMs;
				Report.RayTracingOnlyDeltaGpuMs = Report.VisibleMedianGpuMs - SubGpuMs;
			}
			SetRayTraced(true);
		}

		// Sub-bucket C4: shadow casting OFF only
		if (bTestShadow && WeakTarget.IsValid())
		{
			SetShadowed(false);
			if (RunSubBatch(SubWarm, SubSamp, SubFrameMs, SubGpuMs, SubGtMs))
			{
				Report.bMeasuredShadowOnly = true;
				Report.ShadowOnlyDeltaFrameMs = Report.VisibleMedianFrameMs - SubFrameMs;
				Report.ShadowOnlyDeltaGpuMs = Report.VisibleMedianGpuMs - SubGpuMs;
			}
			SetShadowed(true);
		}

		// State D: target still equipped, camera facing away. Compared with hidden from the same view, because turning the
		// camera also changes what the rest of the scene costs.
		if (Config.bMeasureOffFrustumCost && WeakTarget.IsValid() && WeakWorld.IsValid())
		{
			const FBoxSphereBounds Bounds = WeakTarget->Bounds;
			// A box corner can reach past the bounding sphere, and the in-view test below uses the box.
			const double Radius = FMath::Max3(static_cast<double>(Bounds.SphereRadius), Bounds.BoxExtent.Size(), 10.0);
			FVector Away = Ctx.CamLoc - Bounds.Origin;
			const double CamDist = Away.Size();
			Away = (CamDist > 1.0) ? (Away / CamDist) : FVector::ForwardVector;
			// Keep the camera where it is unless it sits inside the target's bounds.
			const FVector AwayLoc = (CamDist >= Radius * 1.5) ? Ctx.CamLoc : (Bounds.Origin + Away * Radius * 1.5);
			const FRotator AwayRot = Away.Rotation();
			const float Aspect = static_cast<float>(Ctx.ViewportResolution.X) / static_cast<float>(FMath::Max(1, Ctx.ViewportResolution.Y));

			TWeakObjectPtr<APlayerController> WeakPC;
			TWeakObjectPtr<AActor> WeakPrevViewTarget;
			TWeakObjectPtr<ACameraActor> WeakProbeCam;
#if WITH_EDITOR
			FLevelEditorViewportClient* ProbeEditorClient = nullptr;
			FVector ProbeSavedLoc = FVector::ZeroVector;
			FRotator ProbeSavedRot = FRotator::ZeroRotator;
#endif
			auto RestoreProbeCamera = [&]()
			{
				if (APlayerController* PC = WeakPC.Get(); IsValid(PC))
				{
					AActor* Prev = WeakPrevViewTarget.Get();
					PC->SetViewTarget(IsValid(Prev) ? Prev : PC->GetPawn());
					if (PC->PlayerCameraManager) PC->PlayerCameraManager->UpdateCamera(0.0f);
				}
				WeakPC.Reset();
				if (ACameraActor* Cam = WeakProbeCam.Get(); IsValid(Cam)) Cam->Destroy();
				WeakProbeCam.Reset();
#if WITH_EDITOR
				if (ProbeEditorClient != nullptr && GEditor != nullptr && GEditor->GetLevelViewportClients().Contains(ProbeEditorClient))
				{
					ProbeEditorClient->SetViewLocation(ProbeSavedLoc);
					ProbeEditorClient->SetViewRotation(ProbeSavedRot);
				}
				ProbeEditorClient = nullptr;
#endif
				if (HeadlessCaptureComp.IsValid()) HeadlessCaptureComp->SetWorldLocationAndRotation(Ctx.CamLoc, Ctx.CamRot);
			};
			ON_SCOPE_EXIT
			{
				RestoreProbeCamera();
			};

			bool bTurned = !bHardwareRhi; // NullRHI renders nothing, so only the tick policy matters there
			if (HeadlessCaptureComp.IsValid())
			{
				HeadlessCaptureComp->SetWorldLocationAndRotation(AwayLoc, AwayRot);
				bTurned = true;
			}
			else if (Ctx.WeakGameViewport.IsValid())
			{
				// The live player camera drives this viewport, and turning the pawn would orbit a follow camera around the
				// character. Look through a temporary camera instead.
				APlayerController* PC = WeakWorld->GetFirstPlayerController();
				if (IsValid(PC) && PC->PlayerCameraManager)
				{
					FActorSpawnParameters SpawnParams;
					SpawnParams.ObjectFlags |= RF_Transient;
					SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
					if (ACameraActor* Cam = WeakWorld->SpawnActor<ACameraActor>(AwayLoc, AwayRot, SpawnParams))
					{
						Cam->GetCameraComponent()->bConstrainAspectRatio = false;
						Cam->GetCameraComponent()->SetFieldOfView(Ctx.FovDeg);
						WeakProbeCam = Cam;
						WeakPrevViewTarget = PC->GetViewTarget();
						WeakPC = PC;
						PC->SetViewTarget(Cam);
						PC->PlayerCameraManager->UpdateCamera(0.0f);
						bTurned = true;
					}
				}
			}
#if WITH_EDITOR
			else if (Ctx.EditorViewportClient != nullptr && Ctx.ResolveLiveViewport() != nullptr)
			{
				ProbeEditorClient = Ctx.EditorViewportClient;
				ProbeSavedLoc = ProbeEditorClient->GetViewLocation();
				ProbeSavedRot = ProbeEditorClient->GetViewRotation();
				ProbeEditorClient->SetViewLocation(AwayLoc);
				ProbeEditorClient->SetViewRotation(AwayRot);
				bTurned = true;
			}
#endif
			// UE treats a component as recently rendered for a full second of world time, so in PIE let more than a second
			// (66 ticks of at least 1/60 s) pass or visibility-gated ticking would be misread as a leak.
			const int32 AwayWarm = Ctx.bIsPieWorld ? FMath::Max(WarmupFrames, 66) : FMath::Max(WarmupFrames, 8);
			const int32 AwayHiddenWarm = FMath::Max(WarmupFrames, 8);
			const int32 AwaySamp = FMath::Max(SampleFrames, 10);
			Ctx.bStepTargetNow = bStepTarget && bTicksWhileOffscreen;

			auto SetEquipped = [&](bool bEquipped)
			{
				if (UPrimitiveComponent* T = WeakTarget.Get(); IsValid(T))
				{
					T->SetVisibility(bEquipped, false);
					T->SetHiddenInGame(!bEquipped, false);
					T->SetComponentTickEnabled(bEquipped);
					SetClothSuspended(!bEquipped);
				}
				FlushTargetState();
			};

			// Measure hidden both before and after equipped. Turning the camera and GPU clock changes make frame time drift, and a
			// single hidden run would report that drift as cost.
			float HidAFrameMs = 0.0f;
			float HidAGpuMs = 0.0f;
			float HidAGtMs = 0.0f;
			float EqFrameMs = 0.0f;
			float EqGpuMs = 0.0f;
			float EqGtMs = 0.0f;
			float EqStepMs = 0.0f;
			// A GPU changing clock speed mid-run can hide a real cost, so retry once and then report no result rather than a pass.
			for (int32 Attempt = 0; Attempt < 2 && !Report.bOffFrustumProbeValid; ++Attempt)
			{
				bool bProbeOk = bTurned;
				if (bProbeOk)
				{
					SetEquipped(false);
					bProbeOk = RunSubBatch(AwayHiddenWarm, AwaySamp, HidAFrameMs, HidAGpuMs, HidAGtMs);
					SetEquipped(true);
					bProbeOk = bProbeOk && RunSubBatch(AwayWarm, AwaySamp, EqFrameMs, EqGpuMs, EqGtMs);
					EqStepMs = LastSubStepMs;
				}
				if (!bTurned)
				{
					Report.OffFrustumNote = TEXT("No camera could be turned away from the target.");
				}
				else if (!bProbeOk)
				{
					Report.OffFrustumNote = TEXT("World or target became invalid during the off-frustum measurement.");
				}
				else
				{
					// Trust the camera that actually rendered, since a game may override the view target every frame.
					FVector SeenLoc = AwayLoc;
					FRotator SeenRot = AwayRot;
					if (APlayerController* PC = WeakPC.Get(); IsValid(PC)) PC->GetPlayerViewPoint(SeenLoc, SeenRot);
					if (IsBoundsInsideFrustum(BuildCameraFrustum(SeenLoc, SeenRot, Ctx.FovDeg, Aspect), WeakTarget->Bounds))
					{
						bProbeOk = false;
						Report.OffFrustumNote = TEXT("The target stayed in view, so the game overrides the camera or the target moved.");
					}
				}

				if (bProbeOk)
				{
					if (Config.bIsolateDeformerAndClothSubBuckets && Report.bHasActiveClothSim)
					{
						SetClothSuspended(true);
						FlushTargetState();
						if (RunSubBatch(SubWarm, SubSamp, SubFrameMs, SubGpuMs, SubGtMs))
						{
							Report.OffFrustumClothSimDeltaGameThreadMs = EqGtMs - SubGtMs;
							Report.OffFrustumClothSimDeltaGpuMs = EqGpuMs - SubGpuMs;
						}
						SetClothSuspended(false);
					}
					if (bTestRayTracing)
					{
						SetRayTraced(false);
						if (RunSubBatch(SubWarm, SubSamp, SubFrameMs, SubGpuMs, SubGtMs)) Report.OffFrustumRayTracingDeltaGpuMs = EqGpuMs - SubGpuMs;
						SetRayTraced(true);
					}
					if (bTestShadow)
					{
						SetShadowed(false);
						if (RunSubBatch(SubWarm, SubSamp, SubFrameMs, SubGpuMs, SubGtMs)) Report.OffFrustumShadowDeltaGpuMs = EqGpuMs - SubGpuMs;
						SetShadowed(true);
					}
					SetEquipped(false);
					if (RunSubBatch(AwayHiddenWarm, AwaySamp, SubFrameMs, SubGpuMs, SubGtMs))
					{
						const float LimitMs = Config.MaxAllowedOffFrustumAddedMs;
						if (IsOffFrustumMeasurementUnsteady(EqFrameMs, HidAFrameMs, SubFrameMs, LimitMs) ||
							IsOffFrustumMeasurementUnsteady(EqGpuMs, HidAGpuMs, SubGpuMs, LimitMs) ||
							IsOffFrustumMeasurementUnsteady(EqGtMs, HidAGtMs, SubGtMs, LimitMs))
						{
							Report.OffFrustumClothSimDeltaGameThreadMs = 0.0f;
							Report.OffFrustumClothSimDeltaGpuMs = 0.0f;
							Report.OffFrustumRayTracingDeltaGpuMs = 0.0f;
							Report.OffFrustumShadowDeltaGpuMs = 0.0f;
							Report.OffFrustumNote = FString::Printf(
								TEXT("Timings were too unsteady to judge (hidden frame %.2f then %.2f ms, equipped %.2f ms). Run it again under steady load."),
								HidAFrameMs, SubFrameMs, EqFrameMs);
							continue;
						}
						Report.OffFrustumNote.Reset();
						// Count only the cost that shows against both hidden runs.
						SubFrameMs = FMath::Max(SubFrameMs, HidAFrameMs);
						SubGpuMs = FMath::Max(SubGpuMs, HidAGpuMs);
						SubGtMs = FMath::Max(SubGtMs, HidAGtMs);
						Report.bOffFrustumProbeValid = true;
						Report.OffFrustumEquippedMedianFrameMs = EqFrameMs;
						Report.OffFrustumEquippedMedianStepMs = EqStepMs;
						Report.OffFrustumHiddenMedianFrameMs = SubFrameMs;
						Report.OffFrustumAddedFrameMs = EqFrameMs - SubFrameMs;
						Report.OffFrustumAddedGpuMs = EqGpuMs - SubGpuMs;
						Report.OffFrustumAddedGameThreadMs = EqGtMs - SubGtMs;
					}
					else
					{
						Report.OffFrustumNote = TEXT("World or target became invalid during the off-frustum hidden measurement.");
					}
				}
				break;
			}
		}
		else if (!Config.bMeasureOffFrustumCost)
		{
			Report.OffFrustumNote = TEXT("Disabled by bMeasureOffFrustumCost.");
		}

		// Compute visibility cost deltas & ProfileGPU pass attribution
		Report.AddedFrameMs = Report.VisibleMedianFrameMs - Report.HiddenMedianFrameMs;
		Report.AddedGpuMs = Report.VisibleMedianGpuMs - Report.HiddenMedianGpuMs;
		Report.AddedGameThreadMs = Report.VisibleMedianGameThreadMs - Report.HiddenMedianGameThreadMs;
		Report.AddedRenderThreadMs = Report.VisibleMedianRenderThreadMs - Report.HiddenMedianRenderThreadMs;
		Report.FpsDropFromHidden = Report.HiddenMedianFps - Report.VisibleMedianFps;
		Report.AddedDrawCalls = Report.VisibleDrawCalls - Report.HiddenDrawCalls;
		Report.AddedPrimitives = Report.VisiblePrimitives - Report.HiddenPrimitives;

		if (Report.ProfileGpuSampleCount <= 0)
		{
			VisPasses.Reset();
			HidPasses.Reset();
		}
		EvaluateComponentPerfPassDeltasAndBucket(VisPasses, HidPasses, Report);

		// Evaluate pass/fail gates
		if (Config.MaxAllowedAddedFrameMs > 0.0f && Report.AddedFrameMs > Config.MaxAllowedAddedFrameMs)
		{
			Report.FailureCodes.AddUnique(TEXT("PERF_COMPONENT_FRAME_COST_EXCEEDED"));
		}
		if (Config.MaxAllowedAddedGpuMs > 0.0f && Report.AddedGpuMs > Config.MaxAllowedAddedGpuMs)
		{
			Report.FailureCodes.AddUnique(TEXT("PERF_COMPONENT_GPU_COST_EXCEEDED"));
		}
		if (Config.MaxAllowedAddedGameThreadMs > 0.0f && Report.AddedGameThreadMs > Config.MaxAllowedAddedGameThreadMs)
		{
			Report.FailureCodes.AddUnique(TEXT("PERF_COMPONENT_GAMETHREAD_COST_EXCEEDED"));
		}
		if (Config.MinVisibleFpsFloor > 0.0f && Report.VisibleMedianFps > 0.0f &&
			Report.VisibleMedianFps < Config.MinVisibleFpsFloor && Report.AddedFrameMs >= 2.0f)
		{
			Report.FailureCodes.AddUnique(TEXT("PERF_COMPONENT_FPS_FLOOR_BREACHED"));
		}
		if (EvaluateOffFrustumCost(Config, Report))
		{
			Report.FailureCodes.AddUnique(TEXT("PERF_COMPONENT_OFFSCREEN_EQUIPPED_COST_LEAK"));
		}

		Report.bPassed = (Report.FailureCodes.Num() == 0);
		Report.FailureCode = Report.bPassed ? TEXT("NONE") : Report.FailureCodes[0];
		const FString TopPassStr = (Report.TopAddedGpuPasses.Num() > 0)
			? FString::Printf(TEXT("%s (+%.2fms)"), *Report.TopAddedGpuPasses[0].EventName, Report.TopAddedGpuPasses[0].DeltaSelfMs)
			: TEXT("None");
		const FString OutOfViewStr = Report.bOffFrustumProbeValid
			? FString::Printf(TEXT("Frame=%+.2fms GPU=%+.2fms GT=%+.2fms Bucket=%s"),
				Report.OffFrustumAddedFrameMs, Report.OffFrustumAddedGpuMs, Report.OffFrustumAddedGameThreadMs, *Report.OffFrustumCostBucket)
			: FString::Printf(TEXT("not measured (%s)"), *Report.OffFrustumNote);
		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — ComponentPerfDelta] %s (%s) Target=%s(%s) Mode=%s | Vis=%.2fms(%.1fFPS) Hid=%.2fms(%.1fFPS) | AddedFrame=%+.2fms(FPSDrop=%+.1f) GPU=%+.2fms GT=%+.2fms Draws=%+d | Deformer=%+.2fms(GPU %+.2fms) SVE_SkinCacheGPU=%+.2fms ClothSim=%+.2fms(GT %+.2fms,GPU %+.2fms) RT_GPU=%+.2fms Shadow_GPU=%+.2fms | Bucket=%s TopPass=%s(n=%d) | OutOfView: %s"),
			Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
			*Report.FailureCode,
			*Report.TargetComponentName,
			*Report.OwnerActorName,
			*Report.ExecutionMode,
			Report.VisibleMedianFrameMs,
			Report.VisibleMedianFps,
			Report.HiddenMedianFrameMs,
			Report.HiddenMedianFps,
			Report.AddedFrameMs,
			Report.FpsDropFromHidden,
			Report.AddedGpuMs,
			Report.AddedGameThreadMs,
			Report.AddedDrawCalls,
			Report.DeformerOnlyDeltaFrameMs,
			Report.DeformerOnlyDeltaGpuMs,
			Report.AddedSceneExtensionOrSkinCacheGpuMs,
			Report.ClothSimOnlyDeltaFrameMs,
			Report.ClothSimOnlyDeltaGameThreadMs,
			Report.ClothSimOnlyDeltaGpuMs,
			Report.RayTracingOnlyDeltaGpuMs,
			Report.ShadowOnlyDeltaGpuMs,
			*Report.PrimaryCostBucket,
			*TopPassStr,
			Report.ProfileGpuSampleCount,
			*OutOfViewStr);
		SerializeCompPerfJson(Report);
		return Report;
	}
}

#endif // ADO_WITH_PERF_OPTICS

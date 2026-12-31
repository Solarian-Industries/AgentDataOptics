// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "ADO/ADO_RhiGuards.h"
#include "ADO/ADO_OptionalBackends.h"
#include "ADO/ADO_PngStrip.h"

#include "Animation/MorphTarget.h"
#include "AssetCompilingManager.h"
#include "Async/TaskGraphInterfaces.h"
#include "BufferVisualizationData.h"
#include "CachedGeometry.h"
#include "CanvasTypes.h"
#include "ClothingSystemRuntimeTypes.h"
#include "Components/DynamicMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/MeshComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "ContentStreaming.h"
#include "DynamicMesh/DynamicMesh3.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "Engine/Engine.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkinnedAsset.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Engine/TextureRenderTarget2D.h"
#include "EngineModule.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformProcess.h"
#include "LegacyScreenPercentageDriver.h"
#include "MaterialShared.h"
#include "Materials/Material.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialRenderProxy.h"
#include "MeshDescription.h"
#include "Misc/App.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "PackedNormal.h"
#include "PipelineStateCache.h"
#include "PreviewScene.h"
#include "RHI.h"
#include "RHIGPUReadback.h"
#include "RawIndexBuffer.h"
#include "RenderGraphBuilder.h"
#include "RendererInterface.h"
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "RenderingThread.h"
#include "SceneInterface.h"
#include "SceneView.h"
#include "SceneViewExtension.h"
#include "SkeletalRenderPublic.h"
#include "StaticMeshAttributes.h"
#include "StaticMeshResources.h"
#include "TextureCompiler.h"
#include "TextureResource.h"
#include "UObject/UObjectHash.h"
#include "UObject/UnrealType.h"

#if ADO_WITH_GEOMETRY_COLLECTION
	#include "GeometryCollection/GeometryCollection.h"
	#include "GeometryCollection/GeometryCollectionAlgo.h"
	#include "GeometryCollection/GeometryCollectionComponent.h"
	#include "GeometryCollection/GeometryCollectionExternalRenderInterface.h"
	#include "GeometryCollection/GeometryCollectionObject.h"
#endif

namespace ADO_NS
{
	bool IsMultiSizeIndexContainerCPUAccessible(const FMultiSizeIndexContainer& Container)
	{
		if (!Container.IsIndexBufferValid())
		{
			return false;
		}
		const FRawStaticIndexBuffer16or32Interface* IB = Container.GetIndexBuffer();
		if (!IB)
		{
			return false;
		}
		const int32 NumIdx = IB->Num();
		if (NumIdx <= 0)
		{
			return false;
		}
		const int32 ElemBytes = static_cast<int32>(Container.GetDataTypeSize());
		return IB->GetResourceDataSize() >= NumIdx * FMath::Max(ElemBytes, 2);
	}

	namespace RhiGuardsInternal
	{
		static void SynthesizeSmoothNormalsForMissingVertices(
			FActualGpuMeshReadbackData& OutData,
			const TArray<bool>* OptionalHasValidNormal)
		{
			const int32 NumVerts = OutData.WorldPositions.Num();
			if (NumVerts <= 0 || OutData.Indices.Num() < 3)
			{
				return;
			}
			if (OutData.WorldNormals.Num() != NumVerts)
			{
				OutData.WorldNormals.Init(FVector::UpVector, NumVerts);
			}

			bool bAnyMissing = (OptionalHasValidNormal == nullptr || OptionalHasValidNormal->Num() != NumVerts);
			if (!bAnyMissing)
			{
				for (int32 v = 0; v < NumVerts; ++v)
				{
					const bool bValidVert = !OutData.ValidSectionVertexMask.IsValidIndex(v) || OutData.ValidSectionVertexMask[v];
					if (bValidVert && !(*OptionalHasValidNormal)[v])
					{
						bAnyMissing = true;
						break;
					}
				}
			}
			if (!bAnyMissing)
			{
				return;
			}

			TArray<FVector> AccNormals;
			AccNormals.Init(FVector::ZeroVector, NumVerts);
			for (int32 t = 0; t + 2 < OutData.Indices.Num(); t += 3)
			{
				const int32 I0 = static_cast<int32>(OutData.Indices[t]);
				const int32 I1 = static_cast<int32>(OutData.Indices[t + 1]);
				const int32 I2 = static_cast<int32>(OutData.Indices[t + 2]);
				if (!OutData.WorldPositions.IsValidIndex(I0) ||
					!OutData.WorldPositions.IsValidIndex(I1) ||
					!OutData.WorldPositions.IsValidIndex(I2))
				{
					continue;
				}
				const FVector& P0 = OutData.WorldPositions[I0];
				const FVector& P1 = OutData.WorldPositions[I1];
				const FVector& P2 = OutData.WorldPositions[I2];
				if (P0.ContainsNaN() || P1.ContainsNaN() || P2.ContainsNaN())
				{
					continue;
				}
				const FVector FN = FVector::CrossProduct(P2 - P0, P1 - P0);
				if (!FN.ContainsNaN())
				{
					AccNormals[I0] += FN;
					AccNormals[I1] += FN;
					AccNormals[I2] += FN;
				}
			}

			const bool bUpdateTangents = (OutData.WorldTangents.Num() == NumVerts);
			for (int32 v = 0; v < NumVerts; ++v)
			{
				const bool bValidVert = !OutData.ValidSectionVertexMask.IsValidIndex(v) || OutData.ValidSectionVertexMask[v];
				if (!bValidVert) continue;
				if (OptionalHasValidNormal && OptionalHasValidNormal->IsValidIndex(v) && (*OptionalHasValidNormal)[v]) continue;
				if (!AccNormals[v].IsNearlyZero())
				{
					const FVector SmoothN = AccNormals[v].GetSafeNormal();
					OutData.WorldNormals[v] = SmoothN;
					if (bUpdateTangents)
					{
						FVector TanU, TanV;
						SmoothN.FindBestAxisVectors(TanU, TanV);
						OutData.WorldTangents[v] = TanU;
					}
				}
			}
		}
	}

	namespace RhiGuardsInternal
	{
		static void ExtractIdentifierTokens(const FString& InName, TArray<FString>& OutTokens)
		{
			OutTokens.Reset();
			FString Current;
			for (int32 i = 0; i < InName.Len(); ++i)
			{
				const TCHAR Ch = InName[i];
				if (!FChar::IsAlpha(Ch))
				{
					if (!Current.IsEmpty())
					{
						OutTokens.Add(MoveTemp(Current));
						Current.Reset();
					}
					continue;
				}
				const bool bUpper = FChar::IsUpper(Ch);
				if (bUpper && !Current.IsEmpty())
				{
					const bool bPrevLower = (i > 0 && FChar::IsLower(InName[i - 1]));
					const bool bNextLower = (i + 1 < InName.Len() && FChar::IsLower(InName[i + 1]));
					if (bPrevLower || bNextLower)
					{
						OutTokens.Add(MoveTemp(Current));
						Current.Reset();
					}
				}
				Current.AppendChar(FChar::ToLower(Ch));
			}
			if (!Current.IsEmpty())
			{
				OutTokens.Add(MoveTemp(Current));
			}
		}

		static bool HasAnyIdentifierToken(const TArray<FString>& Tokens, std::initializer_list<const TCHAR*> Candidates)
		{
			for (const FString& Tok : Tokens)
			{
				for (const TCHAR* Cand : Candidates)
				{
					if (Tok.Equals(Cand, ESearchCase::CaseSensitive))
					{
						return true;
					}
				}
			}
			return false;
		}

		// Reflection parity with DoesGroomMaterialSlotRequireHairStrandsUsageImpl:
		// resolves each Strands-capable group's effective material slot via UE 5.9 GetMaterialIndexWithFallback
		// (INDEX_NONE -> 0, GroomComponent.cpp:427, 567) gated on HairGroupsLOD::LODs.{bVisible, GeometryType == Strands}.
		// Cards/Meshes-only groups are skipped by GroupCanRenderStrands; mixed Strands+Cards groups with unbound
		// HairGroupsRendering[g] still draw Strands with slot 0 and therefore require MATUSAGE_HairStrands on slot 0.
		static bool ReflectedGroomSlotRequiresStrandsUsage(
			const UObject* GroomAssetObj,
			const TArray<FName>& SlotNames,
			int32 TargetSlotIndex,
			bool* OutFoundProperty = nullptr)
		{
			if (OutFoundProperty)
			{
				*OutFoundProperty = false;
			}
			if (!GroomAssetObj || !GroomAssetObj->GetClass())
			{
				return false;
			}
			const FArrayProperty* RenProp = CastField<FArrayProperty>(GroomAssetObj->GetClass()->FindPropertyByName(TEXT("HairGroupsRendering")));
			const FStructProperty* RenStruct = RenProp ? CastField<FStructProperty>(RenProp->Inner) : nullptr;
			const FNameProperty* RenSlotProp = (RenStruct && RenStruct->Struct)
				? CastField<FNameProperty>(RenStruct->Struct->FindPropertyByName(TEXT("MaterialSlotName")))
				: nullptr;
			if (!RenProp || !RenStruct || !RenSlotProp)
			{
				return false;
			}
			if (OutFoundProperty)
			{
				*OutFoundProperty = true;
			}
			if (TargetSlotIndex < 0)
			{
				return false;
			}

			const FArrayProperty* LodGroupsProp = CastField<FArrayProperty>(GroomAssetObj->GetClass()->FindPropertyByName(TEXT("HairGroupsLOD")));
			const FStructProperty* LodGroupStruct = LodGroupsProp ? CastField<FStructProperty>(LodGroupsProp->Inner) : nullptr;
			const FArrayProperty* LodsArrProp = (LodGroupStruct && LodGroupStruct->Struct)
				? CastField<FArrayProperty>(LodGroupStruct->Struct->FindPropertyByName(TEXT("LODs")))
				: nullptr;
			const FStructProperty* LodStruct = LodsArrProp ? CastField<FStructProperty>(LodsArrProp->Inner) : nullptr;
			const FBoolProperty* VisProp = (LodStruct && LodStruct->Struct)
				? CastField<FBoolProperty>(LodStruct->Struct->FindPropertyByName(TEXT("bVisible")))
				: nullptr;
			const FProperty* GeomProp = (LodStruct && LodStruct->Struct)
				? LodStruct->Struct->FindPropertyByName(TEXT("GeometryType"))
				: nullptr;
			const FEnumProperty* GeomEnumProp = CastField<FEnumProperty>(GeomProp);
			const FByteProperty* GeomByteProp = CastField<FByteProperty>(GeomProp);
			const bool bCanInspectLod = (LodGroupsProp && LodGroupStruct && LodsArrProp && LodStruct && VisProp && (GeomEnumProp || GeomByteProp));

			auto GroupCanRenderStrands = [&](int32 GroupIdx) -> bool
			{
				if (!bCanInspectLod)
				{
					return true;
				}
				FScriptArrayHelper LodGroupsHelper(LodGroupsProp, LodGroupsProp->ContainerPtrToValuePtr<void>(GroomAssetObj));
				if (GroupIdx < 0 || GroupIdx >= LodGroupsHelper.Num())
				{
					return true;
				}
				const void* LodGroupElem = LodGroupsHelper.GetRawPtr(GroupIdx);
				if (!LodGroupElem)
				{
					return true;
				}
				FScriptArrayHelper LodsHelper(LodsArrProp, LodsArrProp->ContainerPtrToValuePtr<void>(LodGroupElem));
				if (LodsHelper.Num() == 0)
				{
					return true;
				}
				for (int32 LodIdx = 0; LodIdx < LodsHelper.Num(); ++LodIdx)
				{
					const void* LodElem = LodsHelper.GetRawPtr(LodIdx);
					if (!LodElem || !VisProp->GetPropertyValue_InContainer(LodElem))
					{
						continue;
					}
					int64 GeomVal = -1;
					if (GeomEnumProp && GeomEnumProp->GetUnderlyingProperty())
					{
						GeomVal = GeomEnumProp->GetUnderlyingProperty()->GetSignedIntPropertyValue(
							GeomEnumProp->ContainerPtrToValuePtr<void>(LodElem));
					}
					else if (GeomByteProp)
					{
						GeomVal = static_cast<int64>(GeomByteProp->GetPropertyValue_InContainer(LodElem));
					}
					// EGroomGeometryType::Strands == 0 (GroomAssetInterpolation.h:35)
					if (GeomVal == 0)
					{
						return true;
					}
				}
				return false;
			};

			FScriptArrayHelper RenHelper(RenProp, RenProp->ContainerPtrToValuePtr<void>(GroomAssetObj));
			for (int32 GroupIdx = 0; GroupIdx < RenHelper.Num(); ++GroupIdx)
			{
				if (!GroupCanRenderStrands(GroupIdx))
				{
					continue;
				}
				const void* RenElem = RenHelper.GetRawPtr(GroupIdx);
				if (!RenElem) continue;
				const FName RenSlotName = RenSlotProp->GetPropertyValue_InContainer(RenElem);
				const int32 RawIdx = SlotNames.Find(RenSlotName);
				const int32 EffectiveIdx = (RawIdx != INDEX_NONE) ? RawIdx : 0;
				if (EffectiveIdx == TargetSlotIndex)
				{
					return true;
				}
			}
			return false;
		}
	}

	bool IsStaticMeshTangentsCPUAccessible(const FStaticMeshVertexBuffer& SMVB, uint32 ExpectedVerts)
	{
		// Match UE 5.9 TResourceArray::Discard(): CPU copy is discarded only when
		// !bNeedsCPUAccess && FPlatformProperties::RequiresCookedData() && !IsRunningCommandlet().
		const bool bCpuRetained = !FPlatformProperties::RequiresCookedData() || IsRunningCommandlet() || SMVB.GetAllowCPUAccess();
		return ExpectedVerts > 0 &&
			SMVB.GetNumVertices() == ExpectedVerts &&
			SMVB.GetTangentData() != nullptr &&
			bCpuRetained;
	}

	bool IsStaticMeshUVsCPUAccessible(const FStaticMeshVertexBuffer& SMVB, uint32 ExpectedVerts)
	{
		const bool bCpuRetained = !FPlatformProperties::RequiresCookedData() || IsRunningCommandlet() || SMVB.GetAllowCPUAccess();
		return ExpectedVerts > 0 &&
			SMVB.GetNumVertices() == ExpectedVerts &&
			SMVB.GetNumTexCoords() > 0 &&
			SMVB.GetTexCoordData() != nullptr &&
			bCpuRetained;
	}

	bool DoesGroomComponentMaterialSlotRequireStrandsUsage(UPrimitiveComponent* GroomComp, int32 TargetSlotIndex)
	{
		if (!GroomComp || TargetSlotIndex < 0)
		{
			return false;
		}
		FGroomBackendHooks GroomHooks;
		if (TryGetGroomBackend(GroomHooks) && GroomHooks.DoesMaterialSlotRequireHairStrandsUsage != nullptr)
		{
			return GroomHooks.DoesMaterialSlotRequireHairStrandsUsage(GroomComp, TargetSlotIndex);
		}

		UObject* GroomAssetObj = nullptr;
		if (GroomComp->GetClass())
		{
			if (const FObjectPropertyBase* GAProp = CastField<FObjectPropertyBase>(GroomComp->GetClass()->FindPropertyByName(TEXT("GroomAsset"))))
			{
				GroomAssetObj = GAProp->GetObjectPropertyValue_InContainer(GroomComp);
			}
			if (!GroomAssetObj)
			{
				if (const FObjectPropertyBase* GAPend = CastField<FObjectPropertyBase>(GroomComp->GetClass()->FindPropertyByName(TEXT("GroomAssetBeingLoaded"))))
				{
					GroomAssetObj = GAPend->GetObjectPropertyValue_InContainer(GroomComp);
				}
			}
		}

		TArray<FName> SlotNames;
		UMaterialInterface* RawSlotMat = nullptr;
		if (const UMeshComponent* MC = Cast<UMeshComponent>(GroomComp); MC && MC->OverrideMaterials.IsValidIndex(TargetSlotIndex))
		{
			RawSlotMat = MC->OverrideMaterials[TargetSlotIndex];
		}
		if (GroomAssetObj && GroomAssetObj->GetClass())
		{
			const FArrayProperty* HairMatsProp = CastField<FArrayProperty>(GroomAssetObj->GetClass()->FindPropertyByName(TEXT("HairGroupsMaterials")));
			const FStructProperty* HairMatStruct = HairMatsProp ? CastField<FStructProperty>(HairMatsProp->Inner) : nullptr;
			const FObjectPropertyBase* MatObjProp = (HairMatStruct && HairMatStruct->Struct)
				? CastField<FObjectPropertyBase>(HairMatStruct->Struct->FindPropertyByName(TEXT("Material")))
				: nullptr;
			const FNameProperty* SlotNameProp = (HairMatStruct && HairMatStruct->Struct)
				? CastField<FNameProperty>(HairMatStruct->Struct->FindPropertyByName(TEXT("SlotName")))
				: nullptr;
			if (HairMatsProp && HairMatStruct)
			{
				FScriptArrayHelper MatArrHelper(HairMatsProp, HairMatsProp->ContainerPtrToValuePtr<void>(GroomAssetObj));
				SlotNames.Reserve(MatArrHelper.Num());
				for (int32 m = 0; m < MatArrHelper.Num(); ++m)
				{
					const void* ElemPtr = MatArrHelper.GetRawPtr(m);
					SlotNames.Add((ElemPtr && SlotNameProp) ? SlotNameProp->GetPropertyValue_InContainer(ElemPtr) : NAME_None);
					if (m == TargetSlotIndex && !RawSlotMat && ElemPtr && MatObjProp)
					{
						RawSlotMat = Cast<UMaterialInterface>(MatObjProp->GetObjectPropertyValue_InContainer(ElemPtr));
					}
				}
			}
		}
		if (SlotNames.IsEmpty())
		{
			SlotNames = GroomComp->GetMaterialSlotNames();
		}

		bool bHasHairGroupsRenderingProp = false;
		const bool bInRenderingStrands = RhiGuardsInternal::ReflectedGroomSlotRequiresStrandsUsage(
			GroomAssetObj, SlotNames, TargetSlotIndex, &bHasHairGroupsRenderingProp);
		if (bHasHairGroupsRenderingProp)
		{
			return bInRenderingStrands;
		}

		const FName SlotName = SlotNames.IsValidIndex(TargetSlotIndex) ? SlotNames[TargetSlotIndex] : NAME_None;
		TArray<FString> SlotTokens;
		if (!SlotName.IsNone())
		{
			RhiGuardsInternal::ExtractIdentifierTokens(SlotName.ToString(), SlotTokens);
		}
		const bool bExplicitStrands = RhiGuardsInternal::HasAnyIdentifierToken(SlotTokens, { TEXT("strand"), TEXT("strands") });
		const bool bNamedCardOrMesh = !bExplicitStrands && RhiGuardsInternal::HasAnyIdentifierToken(
			SlotTokens, { TEXT("card"), TEXT("cards"), TEXT("mesh"), TEXT("meshes"), TEXT("helmet") });
		const UMaterial* BaseMat = RawSlotMat ? RawSlotMat->GetMaterial() : nullptr;
		return bExplicitStrands || (!bNamedCardOrMesh && BaseMat != nullptr && BaseMat->GetShadingModels().HasShadingModel(MSM_Hair));
	}

	bool ComponentUsesDitheredMaskedOpacity(UPrimitiveComponent* Comp)
	{
		if (!Comp)
		{
			return false;
		}
		// Never call virtual UGroomComponent::GetMaterial(MatIdx), which indexes HairGroupsPlatformData unchecked
		// (GroomComponent.cpp:2410) and substitutes Strands_DefaultMaterial.
		const UClass* NativeGroomClass = FindFirstObject<UClass>(TEXT("GroomComponent"), EFindFirstObjectOptions::NativeFirst);
		if ((NativeGroomClass && Comp->IsA(NativeGroomClass)) ||
			(Comp->GetClass() && Comp->GetClass()->GetName().Contains(TEXT("GroomComponent"))))
		{
			return false;
		}
		const int32 NumMats = FMath::Max(Comp->GetNumMaterials(), 1);
		for (int32 MatIdx = 0; MatIdx < NumMats; ++MatIdx)
		{
			UMaterialInterface* MatIf = Comp->GetMaterial(MatIdx);
			if (!MatIf || MatIf->GetBlendMode() != BLEND_Masked)
			{
				continue;
			}
			const UMaterial* BaseMat = MatIf->GetMaterial();
			if (MatIf->IsDitheredLODTransition() || (BaseMat != nullptr && BaseMat->DitherOpacityMask != 0))
			{
				return true;
			}
		}
		return false;
	}

	bool IsSkinWeightsCPUAccessible(const FSkinWeightVertexBuffer* SW, uint32 ExpectedVerts)
	{
		if (!SW || ExpectedVerts == 0 || SW->GetNumVertices() != ExpectedVerts)
		{
			return false;
		}
		const bool bUncookedOrCommandlet = !FPlatformProperties::RequiresCookedData() || IsRunningCommandlet();
		if (!bUncookedOrCommandlet && !SW->GetNeedsCPUAccess())
		{
			return false;
		}
		const FSkinWeightDataVertexBuffer* DataVB = SW->GetDataVertexBuffer();
		if (DataVB == nullptr ||
			DataVB->GetWeightData() == nullptr ||
			DataVB->GetNumVertices() != ExpectedVerts ||
			DataVB->GetVertexDataSize() == 0)
		{
			return false;
		}
#if IS_MONOLITHIC
		// UE 5.9 does not export IsWeightDataValid()/IsLookupDataValid() with ENGINE_API in modular DLL builds.
		if (!DataVB->IsWeightDataValid())
		{
			return false;
		}
#endif
		if (SW->GetVariableBonesPerVertex())
		{
			const FSkinWeightLookupVertexBuffer* LookupVB = SW->GetLookupVertexBuffer();
			if (LookupVB == nullptr ||
				LookupVB->GetLookupData() == nullptr ||
				LookupVB->GetNumVertices() != ExpectedVerts)
			{
				return false;
			}
			if (!bUncookedOrCommandlet && !LookupVB->GetNeedsCPUAccess())
			{
				return false;
			}
#if IS_MONOLITHIC
			if (!LookupVB->IsLookupDataValid())
			{
				return false;
			}
#endif
		}
		return true;
	}

	void CollectActorHierarchyPrimitiveComponents(
		AActor* RootActor,
		TArray<UPrimitiveComponent*>& OutPrimitives,
		bool bIncludeAttachedChildActors)
	{
		OutPrimitives.Reset();
		if (!RootActor)
		{
			return;
		}
		TSet<UPrimitiveComponent*> Seen;
		auto AppendActorPrims = [&](AActor* Act)
		{
			if (!Act) return;
			TInlineComponentArray<UPrimitiveComponent*> ActorPrims(Act);
			for (UPrimitiveComponent* P : ActorPrims)
			{
				if (P && !Seen.Contains(P))
				{
					Seen.Add(P);
					OutPrimitives.Add(P);
				}
			}
		};

		AppendActorPrims(RootActor);
		if (bIncludeAttachedChildActors)
		{
			TArray<AActor*> AttachedActors;
			RootActor->GetAttachedActors(AttachedActors, /*bResetArray=*/false, /*bRecursivelyIncludeAttachedActors=*/true);
			for (AActor* Child : AttachedActors)
			{
				if (!Child || Child == RootActor || Child->IsHidden()) continue;
#if WITH_EDITOR
				if (Child->IsHiddenEd()) continue;
#endif
				AppendActorPrims(Child);
			}
		}
	}

	bool CheckComponentHasFallbackOrInvalidMaterial(UPrimitiveComponent* Comp, bool bVerifyRuntimeShaderMap)
	{
		if (!Comp) return false;
		int32 NumMats = Comp->GetNumMaterials();
		if (NumMats <= 0)
		{
			if (const UDynamicMeshComponent* DynComp = Cast<UDynamicMeshComponent>(Comp))
			{
				return DynComp->GetMesh() != nullptr && DynComp->GetMesh()->TriangleCount() > 0;
			}
			return false;
		}

		const UMaterial* DefaultSurfMat = UMaterial::GetDefaultMaterial(MD_Surface);
		const USkinnedMeshComponent* SkinnedComp = Cast<USkinnedMeshComponent>(Comp);
		const bool bIsSkinned = (SkinnedComp != nullptr);
		const UStaticMeshComponent* StaticComp = Cast<UStaticMeshComponent>(Comp);
		const bool bIsStaticMesh = (StaticComp != nullptr);
		bool bIsNaniteStaticMesh = false;
		if (StaticComp)
		{
			if (StaticComp->SceneProxy != nullptr)
			{
				bIsNaniteStaticMesh = StaticComp->SceneProxy->IsNaniteMesh();
			}
			else if (const UStaticMesh* SM = StaticComp->GetStaticMesh())
			{
				const IConsoleVariable* NaniteCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Nanite"));
				const IConsoleVariable* NaniteProjCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Nanite.ProjectEnabled"));
				const bool bNaniteEnabled = (!NaniteCVar || NaniteCVar->GetInt() != 0) && (!NaniteProjCVar || NaniteProjCVar->GetInt() != 0);
				bool bDisplayNaniteFallback = false;
#if WITH_EDITORONLY_DATA
				bDisplayNaniteFallback = StaticComp->IsDisplayNaniteFallbackMesh();
#endif
				bIsNaniteStaticMesh = bNaniteEnabled && SM->HasValidNaniteData() &&
					!StaticComp->bDisallowNanite && !StaticComp->IsForceDisableNanite() && !bDisplayNaniteFallback;
			}
		}
		const bool bIsInstancedStaticMesh = (Cast<UInstancedStaticMeshComponent>(Comp) != nullptr);
		int32 SkinnedActiveLod = 0;
		bool bUsesMeshDeformerOnActiveLod = false;
		TSet<int32> ClothMaterialSlots;
		if (SkinnedComp)
		{
			const FSkeletalMeshRenderData* SkelRD = SkinnedComp->GetSkeletalMeshRenderData();
			if (SkelRD && SkelRD->LODRenderData.Num() > 0)
			{
				const int32 MaxLod = SkelRD->LODRenderData.Num() - 1;
				const int32 ForcedLodOneBased = SkinnedComp->GetForcedLOD();
				SkinnedActiveLod = (ForcedLodOneBased > 0)
					? FMath::Clamp(ForcedLodOneBased - 1, 0, MaxLod)
					: FMath::Clamp(SkinnedComp->GetPredictedLODLevel(), 0, MaxLod);
				const FSkeletalMeshLODRenderData& ActiveLodData = SkelRD->LODRenderData[SkinnedActiveLod];
				const USkinnedAsset* SkinnedAsset = SkinnedComp->GetSkinnedAsset();
				const FSkeletalMeshLODInfo* ActiveLodInfo = SkinnedAsset ? SkinnedAsset->GetLODInfo(SkinnedActiveLod) : nullptr;
				for (int32 SecIdx = 0; SecIdx < ActiveLodData.RenderSections.Num(); ++SecIdx)
				{
					const FSkelMeshRenderSection& Sec = ActiveLodData.RenderSections[SecIdx];
					if (!Sec.bDisabled && Sec.HasClothingData())
					{
						int32 MappedMatIdx = Sec.MaterialIndex;
						if (ActiveLodInfo && ActiveLodInfo->LODMaterialMap.IsValidIndex(SecIdx) && ActiveLodInfo->LODMaterialMap[SecIdx] != INDEX_NONE)
						{
							MappedMatIdx = ActiveLodInfo->LODMaterialMap[SecIdx];
						}
						ClothMaterialSlots.Add(MappedMatIdx);
					}
				}
			}
			bUsesMeshDeformerOnActiveLod = (SkinnedComp->GetMeshDeformerInstanceForLOD(SkinnedActiveLod) != nullptr);
		}

		// Reflection-based GroomComponent check (zero HairStrandsCore link dependency!)
		bool bIsGroom = false;
		UObject* GroomAssetObj = nullptr;
		FGroomBackendHooks GroomHooks;
		bool bHasGroomSlotHook = false;
		bool bHasGroomMaterialsProp = false;
		TArray<UMaterialInterface*> GroomRawAssetMaterials;
		TArray<FName> SlotNames;
		const UClass* NativeGroomClass = FindFirstObject<UClass>(TEXT("GroomComponent"), EFindFirstObjectOptions::NativeFirst);
		const bool bMatchesGroomClass = (NativeGroomClass && Comp->IsA(NativeGroomClass)) ||
			Comp->GetClass()->GetName().Contains(TEXT("GroomComponent"));
		if (bMatchesGroomClass)
		{
			bIsGroom = true;
			// Skip empty GroomComponents (e.g. unassigned Mustache/Beard slots on female MetaHumans);
			// fall back to GroomAssetBeingLoaded during async groom asset compilation so Pass 1 stays accurate.
			if (const FObjectPropertyBase* GroomAssetProp = CastField<FObjectPropertyBase>(Comp->GetClass()->FindPropertyByName(TEXT("GroomAsset"))))
			{
				GroomAssetObj = GroomAssetProp->GetObjectPropertyValue_InContainer(Comp);
				if (GroomAssetObj == nullptr)
				{
					if (const FObjectPropertyBase* PendingProp = CastField<FObjectPropertyBase>(Comp->GetClass()->FindPropertyByName(TEXT("GroomAssetBeingLoaded"))))
					{
						GroomAssetObj = PendingProp->GetObjectPropertyValue_InContainer(Comp);
					}
				}
				if (GroomAssetObj == nullptr)
				{
					return false;
				}
			}
			// Read UGroomAsset::HairGroupsMaterials directly via reflection instead of calling virtual
			// UGroomComponent::GetMaterial(i), which calls GetMaterial(i, GeomType, bUseDefaultIfIncompatible=true)
			// (GroomComponent.cpp:2440-2444, 2312-2355) — silently substituting HairDefaultMaterial for ANY invalid/
			// WorldGrid/missing-MATUSAGE_HairStrands Strands material AND indexing HairGroupsPlatformData unchecked!
			if (GroomAssetObj && GroomAssetObj->GetClass())
			{
				const FArrayProperty* HairMatsProp = CastField<FArrayProperty>(GroomAssetObj->GetClass()->FindPropertyByName(TEXT("HairGroupsMaterials")));
				const FStructProperty* HairMatStruct = HairMatsProp ? CastField<FStructProperty>(HairMatsProp->Inner) : nullptr;
				const FObjectPropertyBase* MatObjProp = (HairMatStruct && HairMatStruct->Struct)
					? CastField<FObjectPropertyBase>(HairMatStruct->Struct->FindPropertyByName(TEXT("Material")))
					: nullptr;
				const FNameProperty* SlotNameProp = (HairMatStruct && HairMatStruct->Struct)
					? CastField<FNameProperty>(HairMatStruct->Struct->FindPropertyByName(TEXT("SlotName")))
					: nullptr;
				if (HairMatsProp && HairMatStruct && MatObjProp)
				{
					bHasGroomMaterialsProp = true;
					FScriptArrayHelper MatArrHelper(HairMatsProp, HairMatsProp->ContainerPtrToValuePtr<void>(GroomAssetObj));
					GroomRawAssetMaterials.Reserve(MatArrHelper.Num());
					SlotNames.Reserve(MatArrHelper.Num());
					for (int32 m = 0; m < MatArrHelper.Num(); ++m)
					{
						const void* ElemPtr = MatArrHelper.GetRawPtr(m);
						UMaterialInterface* RawMat = ElemPtr ? Cast<UMaterialInterface>(MatObjProp->GetObjectPropertyValue_InContainer(ElemPtr)) : nullptr;
						GroomRawAssetMaterials.Add(RawMat);
						SlotNames.Add((ElemPtr && SlotNameProp) ? SlotNameProp->GetPropertyValue_InContainer(ElemPtr) : NAME_None);
					}
					// Match UGroomComponent::GetNumMaterials() (GroomComponent.cpp:2307) even while GroomAssetBeingLoaded is pending.
					NumMats = FMath::Max(GroomRawAssetMaterials.Num(), 1);
				}
			}
			bHasGroomSlotHook = TryGetGroomBackend(GroomHooks) && (GroomHooks.DoesMaterialSlotRequireHairStrandsUsage != nullptr);
			if (!bHasGroomSlotHook && SlotNames.IsEmpty())
			{
				SlotNames = Comp->GetMaterialSlotNames();
			}
		}
#if ADO_WITH_GEOMETRY_COLLECTION
		const UGeometryCollectionComponent* GCComp = Cast<UGeometryCollectionComponent>(Comp);
		const bool bIsGC = (GCComp != nullptr);
		bool bIsNaniteGC = false;
		if (bIsGC)
		{
			if (GCComp->SceneProxy != nullptr)
			{
				bIsNaniteGC = GCComp->SceneProxy->IsNaniteMesh();
			}
			else if (const UGeometryCollection* RestCol = GCComp->GetRestCollection())
			{
				const IConsoleVariable* NaniteCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Nanite"));
				const IConsoleVariable* GcNaniteCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.GeometryCollection.Nanite"));
				const bool bGcNaniteOn = (!NaniteCVar || NaniteCVar->GetInt() != 0) && (!GcNaniteCVar || GcNaniteCVar->GetInt() != 0);
				bool bHasActiveCustomRenderer = (const_cast<UGeometryCollectionComponent*>(GCComp)->GetCustomRenderer() != nullptr);
				if (!bHasActiveCustomRenderer)
				{
					bool bOverrideCustom = false;
					if (const FBoolProperty* OverProp = FindFProperty<FBoolProperty>(UGeometryCollectionComponent::StaticClass(), TEXT("bOverrideCustomRenderer")))
					{
						bOverrideCustom = OverProp->GetPropertyValue_InContainer(GCComp);
					}
					if (bOverrideCustom)
					{
						if (const FObjectPropertyBase* TypeProp = CastField<FObjectPropertyBase>(UGeometryCollectionComponent::StaticClass()->FindPropertyByName(TEXT("CustomRendererType"))))
						{
							bHasActiveCustomRenderer = (TypeProp->GetObjectPropertyValue_InContainer(GCComp) != nullptr);
						}
					}
					else if (const FObjectPropertyBase* RestTypeProp = CastField<FObjectPropertyBase>(UGeometryCollection::StaticClass()->FindPropertyByName(TEXT("CustomRendererType"))))
					{
						bHasActiveCustomRenderer = (RestTypeProp->GetObjectPropertyValue_InContainer(RestCol) != nullptr);
					}
				}
				bIsNaniteGC = bGcNaniteOn && !bHasActiveCustomRenderer && RestCol->EnableNanite && RestCol->HasNaniteData();
			}
		}
#endif

		for (int32 i = 0; i < NumMats; ++i)
		{
			UMaterialInterface* MatIf = nullptr;
			if (bIsGroom && bHasGroomMaterialsProp)
			{
				if (const UMeshComponent* MeshComp = Cast<UMeshComponent>(Comp))
				{
					if (MeshComp->OverrideMaterials.IsValidIndex(i))
					{
						MatIf = MeshComp->OverrideMaterials[i];
					}
				}
				if (!MatIf)
				{
					if (GroomRawAssetMaterials.IsValidIndex(i))
					{
						MatIf = GroomRawAssetMaterials[i];
					}
					else if (GroomRawAssetMaterials.IsEmpty() && i == 0)
					{
						// Legitimate newly built / procedural UGroomAsset with zero material entries and no override
						// at slot 0: UE binds HairDefaultMaterial cleanly without a broken/fallback material.
						continue;
					}
				}
			}
			else
			{
				MatIf = Comp->GetMaterial(i);
			}
			if (!MatIf) return true;
			UMaterial* BaseMat = MatIf->GetMaterial();
			if (!BaseMat || BaseMat == DefaultSurfMat) return true;
			const FString BaseName = BaseMat->GetName();
			// Do not false-flag UE's legitimate HairDefaultMaterial on HairStrands grooms
			if (BaseName.Contains(TEXT("WorldGridMaterial")) || BaseName.Equals(TEXT("DefaultMaterial"), ESearchCase::IgnoreCase))
			{
				return true;
			}
			// Read-only usage flag check (never call CheckMaterialUsage_Concurrent on the Editor GameThread,
			// which mutates UMaterial assets via SetMaterialUsage(), triggers shader compiles, and returns true!).
			if (!BaseMat->bUsedAsSpecialEngineMaterial)
			{
				if (bIsSkinned)
				{
					// UE 5.9 SkeletalMeshSceneProxy.cpp:245-269: active MeshDeformer LOD requires MATUSAGE_MeshDeformer
					// strictly (not MATUSAGE_SkeletalMesh); clothing sections additionally require MATUSAGE_Clothing.
					const EMaterialUsage RequiredSkinnedUsage = bUsesMeshDeformerOnActiveLod
						? MATUSAGE_MeshDeformer
						: MATUSAGE_SkeletalMesh;
					if (!BaseMat->GetUsageByFlag(RequiredSkinnedUsage)) return true;
					if (ClothMaterialSlots.Contains(i) && !BaseMat->GetUsageByFlag(MATUSAGE_Clothing)) return true;
				}
				// UE 5.9 StaticMeshSceneProxy.cpp:2652 requires MATUSAGE_StaticMesh on non-Nanite static meshes;
				// Nanite::FSceneProxy (NaniteResourcesHelper.h:276) checks MATUSAGE_Nanite and never requires MATUSAGE_StaticMesh.
				if (bIsStaticMesh && !BaseMat->GetUsageByFlag(MATUSAGE_StaticMesh) &&
					!(bIsNaniteStaticMesh && BaseMat->GetUsageByFlag(MATUSAGE_Nanite)))
				{
					return true;
				}
				if (bIsInstancedStaticMesh && !BaseMat->GetUsageByFlag(MATUSAGE_InstancedStaticMeshes))
				{
					return true;
				}
				if (bIsGroom)
				{
					// UE 5.9 IsHairMaterialCompatible only requires MATUSAGE_HairStrands on Strands geometry slots,
					// NOT on Cards or Meshes LOD material slots (which are standard on MetaHuman grooms).
					bool bSlotRequiresStrandsUsage = false;
					if (bHasGroomSlotHook)
					{
						bSlotRequiresStrandsUsage = GroomHooks.DoesMaterialSlotRequireHairStrandsUsage(Comp, i);
					}
					else
					{
						bool bHasHairGroupsRenderingProp = false;
						const bool bInRenderingStrands = RhiGuardsInternal::ReflectedGroomSlotRequiresStrandsUsage(
							GroomAssetObj, SlotNames, i, &bHasHairGroupsRenderingProp);
						if (bHasHairGroupsRenderingProp)
						{
							// Authoritative UE 5.9 UGroomAsset reflection (exact parity with DoesGroomMaterialSlotRequireHairStrandsUsageImpl):
							// Strands-capable groups apply GetMaterialIndexWithFallback (INDEX_NONE -> 0); Cards/Meshes-only groups are skipped.
							bSlotRequiresStrandsUsage = bInRenderingStrands;
						}
						else
						{
							// Non-UGroomAsset custom/mock fallback: only require Strands usage when explicitly
							// named as strands or using MSM_Hair on a non-card/mesh/helmet slot.
							const FName SlotName = SlotNames.IsValidIndex(i) ? SlotNames[i] : NAME_None;
							TArray<FString> SlotTokens;
							if (!SlotName.IsNone())
							{
								RhiGuardsInternal::ExtractIdentifierTokens(SlotName.ToString(), SlotTokens);
							}
							const bool bExplicitStrands = RhiGuardsInternal::HasAnyIdentifierToken(SlotTokens, { TEXT("strand"), TEXT("strands") });
							const bool bNamedCardOrMesh = !bExplicitStrands && RhiGuardsInternal::HasAnyIdentifierToken(
								SlotTokens, { TEXT("card"), TEXT("cards"), TEXT("mesh"), TEXT("meshes"), TEXT("helmet") });
							bSlotRequiresStrandsUsage = bExplicitStrands ||
								(!bNamedCardOrMesh && BaseMat->GetShadingModels().HasShadingModel(MSM_Hair));
						}
					}
					// UE 5.9 GroomComponent.cpp:386-411 (IsHairMaterialCompatible): Strands slots require
					// MATUSAGE_HairStrands, MSM_Hair shading model, and Opaque/Masked blend mode evaluated on MatIf (honoring MIC overrides).
					if (bSlotRequiresStrandsUsage &&
						(!BaseMat->GetUsageByFlag(MATUSAGE_HairStrands) ||
						 !MatIf->GetShadingModels().HasShadingModel(MSM_Hair) ||
						 !IsOpaqueOrMaskedBlendMode(*MatIf)))
					{
						return true;
					}
				}
#if ADO_WITH_GEOMETRY_COLLECTION
				if (bIsGC && !BaseMat->GetUsageByFlag(MATUSAGE_GeometryCollections)) return true;
#endif
			}
#if ADO_WITH_GEOMETRY_COLLECTION
			// UE 5.9 GeometryCollectionSceneProxy.cpp:1339-1358: FNaniteGeometryCollectionSceneProxy replaces
			// any non-opaque/masked or SingleLayerWater material with WorldGridMaterial regardless of usage flags.
			if (bIsNaniteGC && (!IsOpaqueOrMaskedBlendMode(*MatIf) || MatIf->GetShadingModels().HasShadingModel(MSM_SingleLayerWater)))
			{
				return true;
			}
#endif
			// Optional runtime GPU shader-map completeness check (used after PrepareFrameForComponents):
			// if compilation failed or left an incomplete shader map on hardware RHI, UE renders WorldGridMaterial fallback.
			// Query the component's active World feature level (matches MaterialRenderProxy.cpp:871 for Preview Feature Level parity).
			if (bVerifyRuntimeShaderMap && !GUsingNullRHI && GDynamicRHI != nullptr && FApp::CanEverRender())
			{
				EShaderPlatform QuerySP = GMaxRHIShaderPlatform;
				if (const UWorld* CompWorld = Comp->GetWorld())
				{
					const EShaderPlatform WorldSP = GetFeatureLevelShaderPlatform(CompWorld->GetFeatureLevel());
					if (WorldSP != SP_NumPlatforms)
					{
						QuerySP = WorldSP;
					}
				}
				const FMaterialResource* MatRes = MatIf->GetMaterialResource(QuerySP);
				if (!MatRes || !MatRes->IsGameThreadShaderMapComplete())
				{
					return true;
				}
			}
		}
		return false;
	}

	bool IsChaosClothComponent(const UPrimitiveComponent* Comp)
	{
#if ADO_WITH_CHAOS_CLOTH
		if (!Comp) return false;
		if (const UClass* NativeClothClass = FindFirstObject<UClass>(TEXT("ChaosClothComponent"), EFindFirstObjectOptions::NativeFirst))
		{
			if (Comp->IsA(NativeClothClass))
			{
				return true;
			}
		}
		return Comp->GetClass()->GetName().Contains(TEXT("ChaosCloth"));
#else
		(void)Comp;
		return false;
#endif
	}

	USkinnedMeshComponent* SpawnTransientChaosClothComponent(UObject* SkinnedClothAsset, FPreviewScene& Scene)
	{
#if ADO_WITH_CHAOS_CLOTH
		USkinnedAsset* Skinned = Cast<USkinnedAsset>(SkinnedClothAsset);
		if (!Skinned || Cast<USkeletalMesh>(Skinned) != nullptr)
		{
			return nullptr;
		}
		UClass* ClothAssetBaseClass = FindFirstObject<UClass>(TEXT("ChaosClothAssetBase"), EFindFirstObjectOptions::NativeFirst);
		if (!ClothAssetBaseClass || !Skinned->IsA(ClothAssetBaseClass))
		{
			return nullptr;
		}
		UClass* ClothCompClass = FindFirstObject<UClass>(TEXT("ChaosClothComponent"), EFindFirstObjectOptions::NativeFirst);
		if (!ClothCompClass || !ClothCompClass->IsChildOf(USkinnedMeshComponent::StaticClass()))
		{
			return nullptr;
		}
		USkinnedMeshComponent* Comp = NewObject<USkinnedMeshComponent>(GetTransientPackage(), ClothCompClass, NAME_None, RF_Transient);
		if (!Comp) return nullptr;

		if (UFunction* SetAssetFn = ClothCompClass->FindFunctionByName(TEXT("SetAsset")))
		{
			struct FSetAssetParams { UObject* InAsset = nullptr; };
			FSetAssetParams Params;
			Params.InAsset = Skinned;
			Comp->ProcessEvent(SetAssetFn, &Params);
		}
		else
		{
			Comp->SetSkinnedAssetAndUpdate(Skinned, true);
		}
		Scene.AddComponent(Comp, FTransform::Identity);
		return Comp;
#else
		(void)SkinnedClothAsset;
		(void)Scene;
		return nullptr;
#endif
	}

	bool AccumulateActiveMorphTargetPositionDeltas(
		const USkinnedMeshComponent* SkinnedComp,
		int32 LodIndex,
		int32 NumVerts,
		TArray<FVector3f>& OutPreSkinDeltas,
		TArray<FVector3f>* OutOptionalPreSkinTangentZDeltas)
	{
		OutPreSkinDeltas.SetNumZeroed(FMath::Max(NumVerts, 0));
		if (OutOptionalPreSkinTangentZDeltas)
		{
			OutOptionalPreSkinTangentZDeltas->SetNumZeroed(FMath::Max(NumVerts, 0));
		}
		if (!SkinnedComp || NumVerts <= 0 || LodIndex < 0)
		{
			return false;
		}

		bool bHasAnyDelta = false;
		auto AccumulateMorph = [&](const UMorphTarget* MT, float Weight)
		{
			if (!MT || !FMath::IsFinite(Weight) || FMath::IsNearlyZero(Weight, 1.0e-4f) || !MT->HasDataForLOD(LodIndex))
			{
				return;
			}
			// Match UE 5.9 SkeletalRenderCPUSkin.cpp:649 (ApplyMorphBlend clamps TangentZDelta weight to <= 1.0f)
			const float NormalWeight = FMath::Min(Weight, 1.0f);
			for (FMorphTargetDeltaIterator It = MT->GetDeltaIteratorForLOD(LodIndex); !It.AtEnd(); ++It)
			{
				const FMorphTargetDelta& DeltaItem = *It;
				const uint32 SrcV = DeltaItem.SourceIdx;
				if (OutPreSkinDeltas.IsValidIndex(static_cast<int32>(SrcV)))
				{
					OutPreSkinDeltas[SrcV] += DeltaItem.PositionDelta * Weight;
					if (OutOptionalPreSkinTangentZDeltas && !DeltaItem.TangentZDelta.IsNearlyZero(1.0e-5f))
					{
						(*OutOptionalPreSkinTangentZDeltas)[SrcV] += DeltaItem.TangentZDelta * NormalWeight;
					}
					bHasAnyDelta = true;
				}
			}
		};

		if (SkinnedComp->ActiveMorphTargets.Num() > 0)
		{
			for (const auto& ActiveKV : SkinnedComp->ActiveMorphTargets)
			{
				const int32 WeightIdx = ActiveKV.Value;
				if (SkinnedComp->MorphTargetWeights.IsValidIndex(WeightIdx))
				{
					AccumulateMorph(ActiveKV.Key, SkinnedComp->MorphTargetWeights[WeightIdx]);
				}
			}
		}
		else if (const USkeletalMeshComponent* SkelComp = Cast<USkeletalMeshComponent>(SkinnedComp))
		{
			if (const USkeletalMesh* MeshAsset = SkelComp->GetSkeletalMeshAsset())
			{
				for (const auto& CurveKV : SkelComp->GetMorphTargetCurves())
				{
					AccumulateMorph(MeshAsset->FindMorphTarget(CurveKV.Key), CurveKV.Value);
				}
			}
		}
		return bHasAnyDelta;
	}

	FVector3f ComputeSkinnedMorphPositionDelta(
		uint32 VertexIndex,
		const FVector3f& PreSkinDelta,
		const FSkelMeshRenderSection& Section,
		const FSkinWeightVertexBuffer& SkinWeightBuffer,
		const TArray<FMatrix44f>& RefToLocals)
	{
		if (PreSkinDelta.IsNearlyZero(1.0e-5f))
		{
			return FVector3f::ZeroVector;
		}
		const int32 MaxInf = static_cast<int32>(SkinWeightBuffer.GetMaxBoneInfluences());
		FVector3f SkinnedDelta = FVector3f::ZeroVector;
		for (int32 inf = 0; inf < MaxInf; ++inf)
		{
			const uint16 RawW = SkinWeightBuffer.GetBoneWeight(VertexIndex, inf);
			if (RawW == 0) continue;
			const float W = static_cast<float>(RawW) / 65535.0f;
			const uint32 LocBone = SkinWeightBuffer.GetBoneIndex(VertexIndex, inf);
			if (Section.BoneMap.IsValidIndex(static_cast<int32>(LocBone)))
			{
				const FBoneIndexType RefBone = Section.BoneMap[LocBone];
				if (RefToLocals.IsValidIndex(RefBone))
				{
					SkinnedDelta += RefToLocals[RefBone].TransformVector(PreSkinDelta) * W;
				}
			}
		}
		return SkinnedDelta;
	}

	FBaseColorStats EvaluateBaseColorAndHdrOptics(
		const TArray<FLinearColor>& BaseColorPixels,
		const TArray<FLinearColor>& HdrPixels,
		const TArray<bool>& PixelIsForeground,
		int32 ResW,
		int32 ResH,
		UPrimitiveComponent* OptionalComp)
	{
		FBaseColorStats Out;
		if (OptionalComp)
		{
			Out.bFallbackDetected = CheckComponentHasFallbackOrInvalidMaterial(OptionalComp);
		}
		const int32 TotalPx = ResW * ResH;
		if (BaseColorPixels.Num() != TotalPx || PixelIsForeground.Num() != TotalPx)
		{
			return Out;
		}

		double LumSum = 0.0;
		int32 FgCount = 0;
		int32 DarkCoalCount = 0;
		int32 BlownWhiteCount = 0;
		int32 NeutralGreyCount = 0;
		int32 GreyStepPairs = 0;
		int32 CheckedPairs = 0;
		int32 HdrClippedCount = 0;
		const bool bHasHdr = (HdrPixels.Num() == TotalPx);

		for (int32 y = 0; y < ResH; ++y)
		{
			for (int32 x = 0; x < ResW; ++x)
			{
				const int32 Idx = y * ResW + x;
				if (!PixelIsForeground[Idx]) continue;
				++FgCount;
				const FLinearColor& BC = BaseColorPixels[Idx];
				auto IsNeutralGreyPixel = [](const FLinearColor& C, float& OutLum) -> bool
				{
					OutLum = LinearLuminance(C);
					const float MaxV = FMath::Max3(C.R, C.G, C.B);
					const float MinV = FMath::Min3(C.R, C.G, C.B);
					return ((MaxV - MinV) < 0.035f) && (OutLum >= 0.06f && OutLum <= 0.62f);
				};
				float Lum = 0.0f;
				const bool bNeutralGrey = IsNeutralGreyPixel(BC, Lum);
				LumSum += Lum;
				if (Lum < 0.015f) ++DarkCoalCount;
				if (Lum > 0.85f) ++BlownWhiteCount;
				if (bNeutralGrey) ++NeutralGreyCount;

				if (x + 1 < ResW && PixelIsForeground[Idx + 1])
				{
					++CheckedPairs;
					float NextLum = 0.0f;
					if (bNeutralGrey && IsNeutralGreyPixel(BaseColorPixels[Idx + 1], NextLum) &&
						FMath::Abs(Lum - NextLum) > 0.06f && FMath::Abs(Lum - NextLum) < 0.42f)
					{
						++GreyStepPairs;
					}
				}
				if (y + 1 < ResH && PixelIsForeground[Idx + ResW])
				{
					++CheckedPairs;
					float DownLum = 0.0f;
					if (bNeutralGrey && IsNeutralGreyPixel(BaseColorPixels[Idx + ResW], DownLum) &&
						FMath::Abs(Lum - DownLum) > 0.06f && FMath::Abs(Lum - DownLum) < 0.42f)
					{
						++GreyStepPairs;
					}
				}
				if (bHasHdr && LinearLuminance(HdrPixels[Idx]) > 8.0f)
				{
					++HdrClippedCount;
				}
			}
		}

		if (FgCount > 0)
		{
			Out.MeanLuminance = static_cast<float>(LumSum / static_cast<double>(FgCount));
			Out.DarkCoalRatio = static_cast<float>(DarkCoalCount) / static_cast<float>(FgCount);
			Out.BlownWhiteRatio = static_cast<float>(BlownWhiteCount) / static_cast<float>(FgCount);
			Out.HdrClippedRatio = bHasHdr ? (static_cast<float>(HdrClippedCount) / static_cast<float>(FgCount)) : 0.0f;

			const float GreyFrac = static_cast<float>(NeutralGreyCount) / static_cast<float>(FgCount);
			const float StepFrac = (CheckedPairs > 0) ? (static_cast<float>(GreyStepPairs) / static_cast<float>(CheckedPairs)) : 0.0f;
			Out.CheckerboardScore = FMath::Clamp(GreyFrac * FMath::Clamp(StepFrac * 18.0f, 0.0f, 1.0f), 0.0f, 1.0f);
			if (Out.CheckerboardScore > 0.42f)
			{
				Out.bFallbackDetected = true;
			}
		}
		return Out;
	}

	bool ReadActualGpuSkinCacheGeometryForComponent(
		USkinnedMeshComponent* Comp,
		FActualGpuMeshReadbackData& OutData)
	{
		OutData = FActualGpuMeshReadbackData();
		if (!Comp || !Comp->GetSkinnedAsset() || GUsingNullRHI || GDynamicRHI == nullptr || !FApp::CanEverRender())
		{
			return false;
		}

		const FSkeletalMeshRenderData* SkelRenderData = Comp->GetSkeletalMeshRenderData();
		const FSkeletalMeshObject* MeshObj = Comp->GetMeshObject();
		if (!SkelRenderData || !MeshObj)
		{
			return false;
		}

		struct FSectionReadbackRequest
		{
			int32 SectionIndex = INDEX_NONE;
			uint32 VertexBaseIndex = 0;
			uint32 NumVertices = 0;
			uint32 TotalVertexCount = 0;
			uint32 IndexBaseIndex = 0;
			uint32 NumPrimitives = 0;
			uint32 TotalIndexCount = 0;
			FRHIBuffer* PosRhiBuffer = nullptr;
			FRHIBuffer* TanRhiBuffer = nullptr;
			FRHIBuffer* IdxRhiBuffer = nullptr;
			uint32 PosBufferBytes = 0;
			uint32 TanBufferBytes = 0;
			uint32 IdxBufferBytes = 0;
			uint32 IdxElemBytes = 2;
		};

		TArray<FSectionReadbackRequest> SectionRequests;
		TMap<FRHIBuffer*, TUniquePtr<FRHIGPUBufferReadback>> UniqueBufferReadbacks;
		TMap<FRHIBuffer*, uint32> UniqueBufferSizes;
		bool bGotCachedGeom = false;
		int32 ActiveLod = 0;
		FRHIBuffer* Uv0RhiBuffer = nullptr;
		uint32 Uv0RhiBufferBytes = 0u;
		const bool bHasAnyMeshDeformer = (Comp->GetMeshDeformerInstance() != nullptr);
		TArray<bool> LodUsesMeshDeformer;
		LodUsesMeshDeformer.SetNum(SkelRenderData->LODRenderData.Num());
		for (int32 LodIdx = 0; LodIdx < SkelRenderData->LODRenderData.Num(); ++LodIdx)
		{
			LodUsesMeshDeformer[LodIdx] = (Comp->GetMeshDeformerInstanceForLOD(LodIdx) != nullptr);
		}

		ENQUEUE_RENDER_COMMAND(ADOEnqueueActualGpuSkinCacheReadback)(
			[SkelRenderData, MeshObj, bHasAnyMeshDeformer, LodUsesMeshDeformer = MoveTemp(LodUsesMeshDeformer), &SectionRequests, &UniqueBufferReadbacks, &UniqueBufferSizes, &bGotCachedGeom, &ActiveLod, &Uv0RhiBuffer, &Uv0RhiBufferBytes](FRHICommandListImmediate& RHICmdList)
			{
				FCachedGeometry CachedGeom;
				{
					FRDGBuilder GraphBuilder(RHICmdList, RDG_EVENT_NAME("ADO_DataOptics_GetCachedGeometry"));
					if (MeshObj && MeshObj->GetCachedGeometry(GraphBuilder, CachedGeom) && CachedGeom.Sections.Num() > 0)
					{
						bGotCachedGeom = true;
						ActiveLod = CachedGeom.LODIndex;
						const FSkeletalMeshLODRenderData* LodRD = SkelRenderData->LODRenderData.IsValidIndex(ActiveLod)
							? &SkelRenderData->LODRenderData[ActiveLod]
							: nullptr;
						const uint32 LodTotalVerts = LodRD ? LodRD->StaticVertexBuffers.PositionVertexBuffer.GetNumVertices() : 0u;
						if (LodRD && LodTotalVerts > 0u &&
							!IsStaticMeshUVsCPUAccessible(LodRD->StaticVertexBuffers.StaticMeshVertexBuffer, LodTotalVerts) &&
							LodRD->StaticVertexBuffers.StaticMeshVertexBuffer.GetNumTexCoords() > 0u)
						{
							FRHIBuffer* CandUvRhi = LodRD->StaticVertexBuffers.StaticMeshVertexBuffer.TexCoordVertexBuffer.VertexBufferRHI.GetReference();
							if (CandUvRhi && CandUvRhi->GetSize() >= 4u)
							{
								Uv0RhiBuffer = CandUvRhi;
								Uv0RhiBufferBytes = CandUvRhi->GetSize();
							}
						}
						const bool bNeedGpuIndices = LodRD && !IsMultiSizeIndexContainerCPUAccessible(LodRD->MultiSizeIndexContainer);
						const uint32 ContainerElemBytes = (LodRD && LodRD->MultiSizeIndexContainer.IsIndexBufferValid())
							? static_cast<uint32>(LodRD->MultiSizeIndexContainer.GetDataTypeSize())
							: 0u;
						FRHIBuffer* FallbackLodIdxRhi = (bNeedGpuIndices && LodRD->MultiSizeIndexContainer.IsIndexBufferValid() && LodRD->MultiSizeIndexContainer.GetIndexBuffer())
							? LodRD->MultiSizeIndexContainer.GetIndexBuffer()->IndexBufferRHI.GetReference()
							: nullptr;

						for (const FCachedGeometry::Section& Sec : CachedGeom.Sections)
						{
							if (LodRD && LodRD->RenderSections.IsValidIndex(Sec.SectionIndex) && !LodRD->RenderSections[Sec.SectionIndex].IsValid())
							{
								continue;
							}
							if (!Sec.PositionBuffer || !Sec.PositionBuffer->IsBuffer() || Sec.NumVertices == 0 || Sec.TotalVertexCount == 0)
							{
								continue;
							}
							FRHIBuffer* PosBuf = Sec.PositionBuffer->GetBuffer();
							if (!PosBuf)
							{
								continue;
							}
							FSectionReadbackRequest Req;
							Req.SectionIndex = Sec.SectionIndex;
							Req.VertexBaseIndex = Sec.VertexBaseIndex;
							Req.NumVertices = Sec.NumVertices;
							Req.TotalVertexCount = Sec.TotalVertexCount;
							Req.IndexBaseIndex = Sec.IndexBaseIndex;
							Req.NumPrimitives = Sec.NumPrimitives;
							Req.TotalIndexCount = Sec.TotalIndexCount;
							Req.PosRhiBuffer = PosBuf;
							Req.PosBufferBytes = FMath::Min<uint32>(PosBuf->GetSize(), Sec.TotalVertexCount * 12u);
							if (Sec.TangentBuffer && Sec.TangentBuffer->IsBuffer())
							{
								Req.TanRhiBuffer = Sec.TangentBuffer->GetBuffer();
								if (Req.TanRhiBuffer)
								{
									Req.TanBufferBytes = Req.TanRhiBuffer->GetSize();
								}
							}
							if (bNeedGpuIndices)
							{
								FRHIBuffer* IdxBuf = (Sec.IndexBuffer && Sec.IndexBuffer->IsBuffer())
									? Sec.IndexBuffer->GetBuffer()
									: FallbackLodIdxRhi;
								if (IdxBuf && IdxBuf->GetSize() >= 6u)
								{
									Req.IdxRhiBuffer = IdxBuf;
									Req.IdxBufferBytes = IdxBuf->GetSize();
									const uint32 BufStride = IdxBuf->GetStride();
									if (BufStride == 2u)
									{
										Req.IdxElemBytes = 2u;
									}
									else if (BufStride == 4u)
									{
										Req.IdxElemBytes = 4u;
									}
									else
									{
										Req.IdxElemBytes = (ContainerElemBytes == 4u || (ContainerElemBytes == 0u && Sec.TotalIndexCount > 0 && IdxBuf->GetSize() >= Sec.TotalIndexCount * 4u))
											? 4u
											: 2u;
									}
								}
							}
							SectionRequests.Add(Req);
						}
					}
					GraphBuilder.Execute();
				}

				TArray<FRHITransitionInfo> ToCopyTransitions;
				TArray<FRHITransitionInfo> RestoreAllPipeTransitions;
				TArray<FRHITransitionInfo> RestoreGraphicsTransitions;
				auto QueueUniqueBufferCopy = [&](FRHIBuffer* Buf, uint32 NumBytes, const TCHAR* Name, ERHIAccess RestoreAccess, bool bRestoreToAllPipelines)
				{
					if (!Buf || NumBytes == 0 || UniqueBufferReadbacks.Contains(Buf)) return;
					ToCopyTransitions.Add(FRHITransitionInfo(Buf, ERHIAccess::Unknown, ERHIAccess::CopySrc));
					if (bRestoreToAllPipelines)
					{
						RestoreAllPipeTransitions.Add(FRHITransitionInfo(Buf, ERHIAccess::CopySrc, RestoreAccess));
					}
					else
					{
						RestoreGraphicsTransitions.Add(FRHITransitionInfo(Buf, ERHIAccess::CopySrc, RestoreAccess));
					}
					UniqueBufferReadbacks.Add(Buf, MakeUnique<FRHIGPUBufferReadback>(Name));
					UniqueBufferSizes.Add(Buf, NumBytes);
				};

				// Only restore FGPUSkinCache position/tangent buffers to ERHIPipeline::All (HWRT/AsyncCompute);
				// MeshDeformer RDG external buffers (checked per ActiveLod to respect MeshDeformerMaxLOD!)
				// and static index buffers live on ERHIPipeline::Graphics.
				const bool bActiveLodUsesDeformer = LodUsesMeshDeformer.IsValidIndex(ActiveLod)
					? LodUsesMeshDeformer[ActiveLod]
					: bHasAnyMeshDeformer;
				const bool bSkinCacheAllPipes = !bActiveLodUsesDeformer;
				for (const FSectionReadbackRequest& Req : SectionRequests)
				{
					QueueUniqueBufferCopy(Req.PosRhiBuffer, Req.PosBufferBytes, TEXT("ADO_SkinPosRB"), ERHIAccess::VertexOrIndexBuffer | ERHIAccess::SRVMask, bSkinCacheAllPipes);
					QueueUniqueBufferCopy(Req.TanRhiBuffer, Req.TanBufferBytes, TEXT("ADO_SkinTanRB"), ERHIAccess::VertexOrIndexBuffer | ERHIAccess::SRVMask, bSkinCacheAllPipes);
					QueueUniqueBufferCopy(Req.IdxRhiBuffer, Req.IdxBufferBytes, TEXT("ADO_SkinIdxRB"), ERHIAccess::VertexOrIndexBuffer | ERHIAccess::SRVMask, /*bRestoreToAllPipelines=*/false);
				}
				if (Uv0RhiBuffer && Uv0RhiBufferBytes > 0u)
				{
					QueueUniqueBufferCopy(Uv0RhiBuffer, Uv0RhiBufferBytes, TEXT("ADO_SkinUvRB"), ERHIAccess::VertexOrIndexBuffer | ERHIAccess::SRVMask, /*bRestoreToAllPipelines=*/false);
				}

				if (ToCopyTransitions.Num() > 0)
				{
					RHICmdList.Transition(ToCopyTransitions, ERHITransitionCreateFlags::AllowDecayPipelines);
					for (auto& Pair : UniqueBufferReadbacks)
					{
						if (FRHIBuffer* Buf = Pair.Key; Buf && Pair.Value.IsValid())
						{
							const uint32 NumBytes = UniqueBufferSizes.FindRef(Buf);
							if (NumBytes > 0)
							{
								Pair.Value->EnqueueCopy(RHICmdList, Buf, NumBytes);
							}
						}
					}
					if (RestoreAllPipeTransitions.Num() > 0)
					{
						RHICmdList.Transition(RestoreAllPipeTransitions, ERHIPipeline::Graphics, ERHIPipeline::All);
					}
					if (RestoreGraphicsTransitions.Num() > 0)
					{
						RHICmdList.Transition(RestoreGraphicsTransitions);
					}
				}
			});
		FlushRenderingCommands();

		TMap<FRHIBuffer*, TArray<uint8>> CopiedBufferBytes;
		if (UniqueBufferReadbacks.Num() > 0)
		{
			ENQUEUE_RENDER_COMMAND(ADOLockActualGpuSkinCacheReadback)(
				[&UniqueBufferReadbacks, &UniqueBufferSizes, &CopiedBufferBytes](FRHICommandListImmediate& RHICmdList)
				{
					RHICmdList.SubmitAndBlockUntilGPUIdle();
					for (auto& Pair : UniqueBufferReadbacks)
					{
						FRHIBuffer* BufKey = Pair.Key;
						FRHIGPUBufferReadback* RB = Pair.Value.Get();
						const uint32 NumBytes = UniqueBufferSizes.FindRef(BufKey);
						if (RB && NumBytes > 0)
						{
							if (const void* MappedPtr = RB->Lock(NumBytes))
							{
								TArray<uint8>& Dst = CopiedBufferBytes.Add(BufKey);
								Dst.SetNumUninitialized(static_cast<int32>(NumBytes));
								FMemory::Memcpy(Dst.GetData(), MappedPtr, NumBytes);
								RB->Unlock();
							}
						}
					}
					UniqueBufferReadbacks.Empty();
				});
			FlushRenderingCommands();
		}

		if (!bGotCachedGeom || SectionRequests.Num() == 0 || !SkelRenderData->LODRenderData.IsValidIndex(ActiveLod))
		{
			return false;
		}

		const FSkeletalMeshLODRenderData& LODData = SkelRenderData->LODRenderData[ActiveLod];
		const int32 TotalVerts = static_cast<int32>(LODData.StaticVertexBuffers.PositionVertexBuffer.GetNumVertices());
		if (TotalVerts <= 0)
		{
			return false;
		}

		OutData.ActiveLOD = ActiveLod;
		OutData.WorldPositions.Init(FVector::ZeroVector, TotalVerts);
		OutData.WorldNormals.Init(FVector::ForwardVector, TotalVerts);
		OutData.WorldTangents.Init(FVector::RightVector, TotalVerts);
		OutData.WorldBinormalSigns.Init(1.0f, TotalVerts);
		OutData.ValidSectionVertexMask.Init(false, TotalVerts);
		if (IsStaticMeshUVsCPUAccessible(LODData.StaticVertexBuffers.StaticMeshVertexBuffer, static_cast<uint32>(TotalVerts)))
		{
			OutData.UVs0.SetNumUninitialized(TotalVerts);
			for (int32 v = 0; v < TotalVerts; ++v)
			{
				OutData.UVs0[v] = LODData.StaticVertexBuffers.StaticMeshVertexBuffer.GetVertexUV(static_cast<uint32>(v), 0);
			}
		}
		else if (Uv0RhiBuffer != nullptr)
		{
			if (const TArray<uint8>* RawUvBytes = CopiedBufferBytes.Find(Uv0RhiBuffer))
			{
				const uint32 NumUvCh = LODData.StaticVertexBuffers.StaticMeshVertexBuffer.GetNumTexCoords();
				const bool bFullPrecUv = LODData.StaticVertexBuffers.StaticMeshVertexBuffer.GetUseFullPrecisionUVs();
				const uint32 ChBytes = bFullPrecUv ? sizeof(FVector2f) : sizeof(FVector2DHalf);
				const uint32 VertUvStride = NumUvCh * ChBytes;
				if (NumUvCh > 0u && VertUvStride > 0u && static_cast<uint32>(RawUvBytes->Num()) >= static_cast<uint32>(TotalVerts) * VertUvStride)
				{
					OutData.UVs0.SetNumUninitialized(TotalVerts);
					const uint8* BasePtr = RawUvBytes->GetData();
					for (int32 v = 0; v < TotalVerts; ++v)
					{
						const uint8* ElemPtr = BasePtr + static_cast<size_t>(v) * VertUvStride;
						if (bFullPrecUv)
						{
							OutData.UVs0[v] = *reinterpret_cast<const FVector2f*>(ElemPtr);
						}
						else
						{
							OutData.UVs0[v] = FVector2f(*reinterpret_cast<const FVector2DHalf*>(ElemPtr));
						}
					}
				}
			}
		}

		const FTransform CompToWorld = Comp->GetComponentTransform();
		const float MirrorSign = (CompToWorld.GetDeterminant() < 0.0) ? -1.0f : 1.0f;
		const FVector CompScale = CompToWorld.GetScale3D();
		const FVector InvSafeScale(
			FMath::Abs(CompScale.X) > 1.0e-5 ? (1.0 / CompScale.X) : 1.0,
			FMath::Abs(CompScale.Y) > 1.0e-5 ? (1.0 / CompScale.Y) : 1.0,
			FMath::Abs(CompScale.Z) > 1.0e-5 ? (1.0 / CompScale.Z) : 1.0);
		const FQuat CompRot = CompToWorld.GetRotation();
		const bool bHighPrecisionTangents = LODData.StaticVertexBuffers.StaticMeshVertexBuffer.GetUseHighPrecisionTangentBasis();

		TArray<bool> HasGpuNormal;
		HasGpuNormal.Init(false, TotalVerts);
		int32 PopulatedVerts = 0;
		for (const FSectionReadbackRequest& Req : SectionRequests)
		{
			const TArray<uint8>* RawPos = CopiedBufferBytes.Find(Req.PosRhiBuffer);
			if (!RawPos || RawPos->Num() < 12) continue;
			const TArray<uint8>* RawTan = Req.TanRhiBuffer ? CopiedBufferBytes.Find(Req.TanRhiBuffer) : nullptr;
			const uint32 TanStride = (RawTan && Req.TotalVertexCount > 0)
				? (static_cast<uint32>(RawTan->Num()) / Req.TotalVertexCount)
				: 0u;

			const uint32 EndVert = FMath::Min<uint32>(Req.VertexBaseIndex + Req.NumVertices, static_cast<uint32>(TotalVerts));
			for (uint32 v = Req.VertexBaseIndex; v < EndVert; ++v)
			{
				const uint32 ByteOff = v * 12u;
				if (ByteOff + 12u > static_cast<uint32>(RawPos->Num())) break;
				const float* PosFloats = reinterpret_cast<const float*>(RawPos->GetData() + ByteOff);
				OutData.WorldPositions[v] = CompToWorld.TransformPosition(FVector(PosFloats[0], PosFloats[1], PosFloats[2]));

				const bool bUse16ByteTangents = (TanStride == 16u) || (TanStride == 0u && bHighPrecisionTangents);
				if (RawTan && bUse16ByteTangents && static_cast<uint32>(RawTan->Num()) >= (v + 1u) * 16u)
				{
					const FPackedRGBA16N* Pair16 = reinterpret_cast<const FPackedRGBA16N*>(RawTan->GetData() + v * 16u);
					const FVector LocalTanX = Pair16[0].ToFVector().GetSafeNormal();
					const FVector4f LocalNorm4 = Pair16[1].ToFVector4f();
					const FVector LocalNorm = FVector(LocalNorm4.X, LocalNorm4.Y, LocalNorm4.Z).GetSafeNormal();
					if (!LocalNorm.IsNearlyZero())
					{
						OutData.WorldNormals[v] = CompRot.RotateVector(LocalNorm * InvSafeScale).GetSafeNormal();
						HasGpuNormal[v] = true;
					}
					if (!LocalTanX.IsNearlyZero())
					{
						OutData.WorldTangents[v] = CompRot.RotateVector(LocalTanX * CompScale).GetSafeNormal();
					}
					OutData.WorldBinormalSigns[v] = ((LocalNorm4.W < 0.0f) ? -1.0f : 1.0f) * MirrorSign;
				}
				else if (RawTan && !bUse16ByteTangents && static_cast<uint32>(RawTan->Num()) >= (v + 1u) * 8u)
				{
					const FPackedNormal* Pair8 = reinterpret_cast<const FPackedNormal*>(RawTan->GetData() + v * 8u);
					const FVector LocalTanX = Pair8[0].ToFVector().GetSafeNormal();
					const FVector4f LocalNorm4 = Pair8[1].ToFVector4f();
					const FVector LocalNorm = FVector(LocalNorm4.X, LocalNorm4.Y, LocalNorm4.Z).GetSafeNormal();
					if (!LocalNorm.IsNearlyZero())
					{
						OutData.WorldNormals[v] = CompRot.RotateVector(LocalNorm * InvSafeScale).GetSafeNormal();
						HasGpuNormal[v] = true;
					}
					if (!LocalTanX.IsNearlyZero())
					{
						OutData.WorldTangents[v] = CompRot.RotateVector(LocalTanX * CompScale).GetSafeNormal();
					}
					OutData.WorldBinormalSigns[v] = ((LocalNorm4.W < 0.0f) ? -1.0f : 1.0f) * MirrorSign;
				}
				if (!OutData.ValidSectionVertexMask[v])
				{
					OutData.ValidSectionVertexMask[v] = true;
					++PopulatedVerts;
				}
			}
		}

		if (IsMultiSizeIndexContainerCPUAccessible(LODData.MultiSizeIndexContainer))
		{
			LODData.MultiSizeIndexContainer.GetIndexBuffer(OutData.Indices);
		}
		else
		{
			TSet<FRHIBuffer*> BuffersWithValidSectionRanges;
			for (const FSectionReadbackRequest& Req : SectionRequests)
			{
				if (Req.IdxRhiBuffer && Req.NumPrimitives > 0)
				{
					BuffersWithValidSectionRanges.Add(Req.IdxRhiBuffer);
				}
			}

			TSet<FRHIBuffer*> UnpackedFullBuffers;
			for (const FSectionReadbackRequest& Req : SectionRequests)
			{
				if (!Req.IdxRhiBuffer) continue;
				if (UnpackedFullBuffers.Contains(Req.IdxRhiBuffer)) continue;
				const TArray<uint8>* RawIdxBytes = CopiedBufferBytes.Find(Req.IdxRhiBuffer);
				if (!RawIdxBytes || RawIdxBytes->Num() < static_cast<int32>(Req.IdxElemBytes * 3u)) continue;
				const uint32 MaxIndicesInBuf = static_cast<uint32>(RawIdxBytes->Num()) / FMath::Max(Req.IdxElemBytes, 2u);
				uint32 FirstIdx = 0u;
				uint32 EndIdx = MaxIndicesInBuf;
				if (Req.NumPrimitives > 0 && Req.IndexBaseIndex + Req.NumPrimitives * 3u <= MaxIndicesInBuf)
				{
					FirstIdx = Req.IndexBaseIndex;
					EndIdx = Req.IndexBaseIndex + Req.NumPrimitives * 3u;
				}
				else if (Req.NumPrimitives == 0 && BuffersWithValidSectionRanges.Contains(Req.IdxRhiBuffer))
				{
					// Empty/disabled section sharing a buffer with populated sections: do not re-unpack the entire buffer.
					continue;
				}
				else
				{
					UnpackedFullBuffers.Add(Req.IdxRhiBuffer);
				}

				OutData.Indices.Reserve(OutData.Indices.Num() + static_cast<int32>(EndIdx - FirstIdx));
				if (Req.IdxElemBytes == 4u)
				{
					const uint32* Ptr32 = reinterpret_cast<const uint32*>(RawIdxBytes->GetData());
					for (uint32 k = FirstIdx; k < EndIdx; ++k)
					{
						OutData.Indices.Add(Ptr32[k]);
					}
				}
				else
				{
					const uint16* Ptr16 = reinterpret_cast<const uint16*>(RawIdxBytes->GetData());
					for (uint32 k = FirstIdx; k < EndIdx; ++k)
					{
						OutData.Indices.Add(static_cast<uint32>(Ptr16[k]));
					}
				}
			}
		}

		if (CompToWorld.GetDeterminant() < 0.0)
		{
			for (int32 t = 0; t + 2 < OutData.Indices.Num(); t += 3)
			{
				Swap(OutData.Indices[t + 1], OutData.Indices[t + 2]);
			}
		}

		// For MeshDeformer/SkinCache sections without GPU tangent readback, synthesize area-weighted smooth normals
		// from the GPU-readback positions + indices rather than falling back to un-skinned bind-pose VertexTangentZ.
		RhiGuardsInternal::SynthesizeSmoothNormalsForMissingVertices(OutData, &HasGpuNormal);

		// Populate per-triangle TwoSided material flags directly from each triangle's owning FSkelMeshRenderSection
		// vertex span [Sec.BaseVertexIndex, Sec.BaseVertexIndex + Sec.NumVertices) — exact across CPU index containers,
		// subrange GPU readbacks, LOD-wide deformer index buffers, and padded 0-based section-local index buffers alike.
		{
			const int32 NumTris = OutData.Indices.Num() / 3;
			if (NumTris > 0 && LODData.RenderSections.Num() > 0)
			{
				const USkeletalMesh* SkelMeshMat = Cast<USkeletalMesh>(Comp->GetSkinnedAsset());
				const FSkeletalMeshLODInfo* LodInfoMat = SkelMeshMat ? SkelMeshMat->GetLODInfo(ActiveLod) : nullptr;
				const TArray<int32>* LodMatMap = LodInfoMat ? &LodInfoMat->LODMaterialMap : nullptr;
				auto IsRenderSectionTwoSided = [&](int32 SecIdx) -> bool
				{
					if (!LODData.RenderSections.IsValidIndex(SecIdx)) return false;
					const FSkelMeshRenderSection& Sec = LODData.RenderSections[SecIdx];
					const int32 MatIdx = (LodMatMap && LodMatMap->IsValidIndex(SecIdx) && (*LodMatMap)[SecIdx] >= 0)
						? (*LodMatMap)[SecIdx]
						: static_cast<int32>(Sec.MaterialIndex);
					UMaterialInterface* Mat = Comp->GetMaterial(MatIdx);
					return (Mat != nullptr && Mat->IsTwoSided());
				};

				TArray<int32> VertexToSection;
				VertexToSection.Init(INDEX_NONE, TotalVerts);
				TArray<uint8> SectionTwoSided;
				SectionTwoSided.Init(0u, LODData.RenderSections.Num());
				bool bAnySingleSided = false;
				for (int32 SecIdx = 0; SecIdx < LODData.RenderSections.Num(); ++SecIdx)
				{
					const FSkelMeshRenderSection& Sec = LODData.RenderSections[SecIdx];
					if (Sec.bDisabled || Sec.NumVertices == 0) continue;
					const bool bTwoSided = IsRenderSectionTwoSided(SecIdx);
					SectionTwoSided[SecIdx] = bTwoSided ? 1u : 0u;
					if (!bTwoSided) bAnySingleSided = true;
					const uint32 EndV = FMath::Min<uint32>(Sec.BaseVertexIndex + Sec.NumVertices, static_cast<uint32>(TotalVerts));
					for (uint32 v = Sec.BaseVertexIndex; v < EndV; ++v)
					{
						VertexToSection[static_cast<int32>(v)] = SecIdx;
					}
				}

				if (bAnySingleSided)
				{
					TBitArray<> TriTwoSided(false, NumTris);
					for (int32 ti = 0; ti < NumTris; ++ti)
					{
						const uint32 I0 = OutData.Indices[ti * 3];
						const uint32 I1 = OutData.Indices[ti * 3 + 1];
						const uint32 I2 = OutData.Indices[ti * 3 + 2];
						int32 OwnerSec = (I0 < static_cast<uint32>(TotalVerts)) ? VertexToSection[static_cast<int32>(I0)] : INDEX_NONE;
						if (OwnerSec == INDEX_NONE && I1 < static_cast<uint32>(TotalVerts)) OwnerSec = VertexToSection[static_cast<int32>(I1)];
						if (OwnerSec == INDEX_NONE && I2 < static_cast<uint32>(TotalVerts)) OwnerSec = VertexToSection[static_cast<int32>(I2)];
						if (OwnerSec != INDEX_NONE && SectionTwoSided.IsValidIndex(OwnerSec))
						{
							TriTwoSided[ti] = (SectionTwoSided[OwnerSec] != 0u);
						}
					}
					OutData.bHasSingleSidedSections = true;
					OutData.TriangleTwoSidedMask = MoveTemp(TriTwoSided);
				}
			}
		}

		OutData.bReadFromGpuVram = (PopulatedVerts > 0);
		return OutData.bReadFromGpuVram;
	}

	bool ExtractActualWorldGeometryForPrimitive(
		UPrimitiveComponent* PrimComp,
		FActualGpuMeshReadbackData& OutData)
	{
		OutData = FActualGpuMeshReadbackData();
		if (!PrimComp) return false;

		const FTransform CompToWorld = PrimComp->GetComponentTransform();
		const FVector CompScale = CompToWorld.GetScale3D();
		const FVector InvSafeScale(
			FMath::Abs(CompScale.X) > 1.0e-5 ? (1.0 / CompScale.X) : 1.0,
			FMath::Abs(CompScale.Y) > 1.0e-5 ? (1.0 / CompScale.Y) : 1.0,
			FMath::Abs(CompScale.Z) > 1.0e-5 ? (1.0 / CompScale.Z) : 1.0);
		const FQuat CompRot = CompToWorld.GetRotation();
		const bool bCompMirrored = (CompToWorld.GetDeterminant() < 0.0);
		auto FixWindingIfMirrored = [](TArray<uint32>& Indices, bool bMirrored)
		{
			if (!bMirrored) return;
			for (int32 t = 0; t + 2 < Indices.Num(); t += 3)
			{
				Swap(Indices[t + 1], Indices[t + 2]);
			}
		};

		if (USkinnedMeshComponent* SkinnedComp = Cast<USkinnedMeshComponent>(PrimComp))
		{
			const FSkeletalMeshRenderData* RD = SkinnedComp->GetSkeletalMeshRenderData();
			const USkeletalMesh* SkelAssetCheck = Cast<USkeletalMesh>(SkinnedComp->GetSkinnedAsset());
			const int32 NumRenderLods = (RD != nullptr) ? RD->LODRenderData.Num() : 0;
			const int32 NumAssetLods = SkelAssetCheck ? SkelAssetCheck->GetLODNum() : NumRenderLods;
			const int32 MaxLodIdx = FMath::Max(FMath::Max(NumRenderLods, NumAssetLods) - 1, 0);
			const int32 MinLodIdx = (SkinnedComp->GetSkinnedAsset() != nullptr && RD != nullptr && RD->LODRenderData.Num() > 0)
				? FMath::Clamp(SkinnedComp->ComputeMinLOD(), 0, MaxLodIdx)
				: 0;
			const int32 ForcedLodOneBased = SkinnedComp->GetForcedLOD();
			int32 RequestedLod = (ForcedLodOneBased > 0)
				? FMath::Clamp(ForcedLodOneBased - 1, MinLodIdx, MaxLodIdx)
				: FMath::Clamp(SkinnedComp->GetPredictedLODLevel(), MinLodIdx, MaxLodIdx);
			if (RD && SkinnedComp->GetSkinnedAsset() && SkinnedComp->GetMeshObject() != nullptr)
			{
				const bool bStreamable = SkinnedComp->GetSkinnedAsset()->IsStreamable();
				if (bStreamable || !IStreamingManager::Get().IsRenderAssetStreamingEnabled(EStreamableRenderAssetType::SkeletalMesh))
				{
					RequestedLod = FMath::Max<int32>(RequestedLod, RD->PendingFirstLODIdx);
				}
				if (bStreamable)
				{
					RequestedLod = FMath::Max<int32>(RequestedLod, RD->CurrentFirstLODIdx);
				}
				RequestedLod = FMath::Clamp(RequestedLod, 0, MaxLodIdx);
			}
			const int32 FallbackLod = (SkelAssetCheck && SkelAssetCheck->IsValidLODIndex(RequestedLod) && SkelAssetCheck->HasMeshDescription(RequestedLod))
				? RequestedLod
				: 0;
			const bool bHasFallbackMD = (SkelAssetCheck != nullptr && SkelAssetCheck->IsValidLODIndex(FallbackLod) && SkelAssetCheck->HasMeshDescription(FallbackLod));

			if (RD && RD->LODRenderData.Num() > 0)
			{
				const int32 RenderLod = FMath::Clamp(RequestedLod, 0, RD->LODRenderData.Num() - 1);
				const FSkeletalMeshLODRenderData& LODData = RD->LODRenderData[RenderLod];
				const uint32 NumV = LODData.StaticVertexBuffers.PositionVertexBuffer.GetNumVertices();
				const bool bHasCPUIdx = IsMultiSizeIndexContainerCPUAccessible(LODData.MultiSizeIndexContainer);
				const bool bPosCpuRetained =
					!FPlatformProperties::RequiresCookedData() ||
					IsRunningCommandlet() ||
					LODData.StaticVertexBuffers.PositionVertexBuffer.GetAllowCPUAccess();
				if (NumV > 0 &&
					LODData.StaticVertexBuffers.PositionVertexBuffer.GetVertexData() != nullptr &&
					bPosCpuRetained &&
					(bHasCPUIdx || !bHasFallbackMD))
				{
					OutData.ActiveLOD = RenderLod;
					OutData.WorldPositions.SetNumUninitialized(NumV);
					OutData.WorldNormals.Init(FVector::UpVector, NumV);
					OutData.WorldTangents.Init(FVector::RightVector, NumV);
					OutData.WorldBinormalSigns.Init(bCompMirrored ? -1.0f : 1.0f, NumV);

					TArray<int32> VertToSectionIdx;
					VertToSectionIdx.Init(INDEX_NONE, NumV);
					const bool bHasRenderSections = (LODData.RenderSections.Num() > 0);
					if (bHasRenderSections)
					{
						OutData.ValidSectionVertexMask.Init(false, NumV);
						for (int32 s = 0; s < LODData.RenderSections.Num(); ++s)
						{
							const FSkelMeshRenderSection& Sec = LODData.RenderSections[s];
							if (Sec.bDisabled) continue;
							const uint32 EndV = FMath::Min<uint32>(Sec.BaseVertexIndex + Sec.NumVertices, NumV);
							for (uint32 v = Sec.BaseVertexIndex; v < EndV; ++v)
							{
								VertToSectionIdx[v] = s;
								OutData.ValidSectionVertexMask[v] = true;
							}
						}
					}
					else
					{
						OutData.ValidSectionVertexMask.Init(true, NumV);
					}

					TArray<FVector3f> SkinnedLocal;
					TArray<FMatrix44f> RefToLocals;
					const FSkinWeightVertexBuffer* SW = SkinnedComp->GetSkinWeightBuffer(RenderLod);
					bool bUsedSkinned = false;
					// UE 5.9 SkinnedMeshComponent.cpp:6428-6433 fatally checks LeaderBoneMap.Num() == RefSkeleton.GetNum()
					// inside ComputeSkinnedPositions even when bCachedMatrices==true; guard before calling!
					const bool bLeaderMapValidForComputeSkinned =
						!SkinnedComp->LeaderPoseComponent.IsValid() ||
						(SkinnedComp->GetSkinnedAsset() != nullptr &&
						 SkinnedComp->GetLeaderBoneMap().Num() == SkinnedComp->GetSkinnedAsset()->GetRefSkeleton().GetNum());
					if (bHasRenderSections && SW && bLeaderMapValidForComputeSkinned && IsSkinWeightsCPUAccessible(SW, NumV))
					{
						SkinnedComp->GetCurrentRefToLocalMatrices(RefToLocals, RenderLod);
						if (RefToLocals.Num() > 0)
						{
							USkinnedMeshComponent::ComputeSkinnedPositions(SkinnedComp, SkinnedLocal, RefToLocals, LODData, *SW);
							bUsedSkinned = (SkinnedLocal.Num() == static_cast<int32>(NumV));
						}
					}

					TArray<FVector3f> PreSkinMorphDelta;
					TArray<FVector3f> PreSkinMorphTangentZDelta;
					const bool bHasMorphDeltas = AccumulateActiveMorphTargetPositionDeltas(
						SkinnedComp,
						RenderLod,
						static_cast<int32>(NumV),
						PreSkinMorphDelta,
						&PreSkinMorphTangentZDelta);
					if (bHasMorphDeltas && bUsedSkinned && SW)
					{
						for (uint32 v = 0; v < NumV; ++v)
						{
							if (PreSkinMorphDelta[v].IsNearlyZero(1.0e-5f)) continue;
							const int32 SecIdx = VertToSectionIdx.IsValidIndex(static_cast<int32>(v)) ? VertToSectionIdx[v] : INDEX_NONE;
							if (SecIdx != INDEX_NONE)
							{
								SkinnedLocal[v] += ComputeSkinnedMorphPositionDelta(
									v,
									PreSkinMorphDelta[v],
									LODData.RenderSections[SecIdx],
									*SW,
									RefToLocals);
							}
						}
					}

					const int32 MaxInf = (bUsedSkinned && SW) ? static_cast<int32>(SW->GetMaxBoneInfluences()) : 0;
					const bool bHasTan = IsStaticMeshTangentsCPUAccessible(LODData.StaticVertexBuffers.StaticMeshVertexBuffer, NumV);
					if (IsStaticMeshUVsCPUAccessible(LODData.StaticVertexBuffers.StaticMeshVertexBuffer, NumV))
					{
						OutData.UVs0.SetNumUninitialized(NumV);
						for (uint32 v = 0; v < NumV; ++v)
						{
							OutData.UVs0[v] = LODData.StaticVertexBuffers.StaticMeshVertexBuffer.GetVertexUV(v, 0);
						}
					}

					// Query active Chaos Cloth simulation data (covers BOTH USkeletalMeshComponent and UChaosClothComponent
					// via USkinnedMeshComponent::GetUpdateClothSimulationData_AnyThread) so -NullRHI and
					// r.SkinCache.CompileShaders=0 read back real simulated cloth rather than rigid LBS skinning!
					TMap<int32, FClothSimulData> ClothSimulDataMap;
					FMatrix ClothLocalToWorld = FMatrix::Identity;
					float ClothBlendWeight = 0.0f;
					if (LODData.HasClothData())
					{
						SkinnedComp->GetUpdateClothSimulationData_AnyThread(ClothSimulDataMap, ClothLocalToWorld, ClothBlendWeight);
					}
					const bool bHasActiveClothSim = (ClothBlendWeight > KINDA_SMALL_NUMBER && ClothSimulDataMap.Num() > 0);
					const FVector WorldScaleAbs(
						FMath::Max(FMath::Abs(CompScale.X), 1.0e-5),
						FMath::Max(FMath::Abs(CompScale.Y), 1.0e-5),
						FMath::Max(FMath::Abs(CompScale.Z), 1.0e-5));

					TArray<bool> HasValidNormal;
					HasValidNormal.Init(false, NumV);
					for (uint32 v = 0; v < NumV; ++v)
					{
						const int32 SecIdx = VertToSectionIdx.IsValidIndex(static_cast<int32>(v)) ? VertToSectionIdx[v] : INDEX_NONE;
						const bool bVertInActiveSection = (SecIdx != INDEX_NONE);
						FVector3f LP = (bUsedSkinned && bVertInActiveSection)
							? SkinnedLocal[v]
							: LODData.StaticVertexBuffers.PositionVertexBuffer.VertexPosition(v);
						if (!(bUsedSkinned && bVertInActiveSection) && bHasMorphDeltas)
						{
							LP += PreSkinMorphDelta[v];
						}
						FVector WorldP = CompToWorld.TransformPosition(FVector(LP));
						FVector WorldN = OutData.WorldNormals[v];
						FVector WorldT = OutData.WorldTangents[v];
						if (bHasTan)
						{
							const FVector4f RawTanZ4 = LODData.StaticVertexBuffers.StaticMeshVertexBuffer.VertexTangentZ(v);
							OutData.WorldBinormalSigns[v] = ((RawTanZ4.W < 0.0f) ? -1.0f : 1.0f) * (bCompMirrored ? -1.0f : 1.0f);
							FVector3f LocalN3f(RawTanZ4.X, RawTanZ4.Y, RawTanZ4.Z);
							FVector3f LocalT3f = LODData.StaticVertexBuffers.StaticMeshVertexBuffer.VertexTangentX(v);
							if (bHasMorphDeltas && PreSkinMorphTangentZDelta.IsValidIndex(static_cast<int32>(v)) &&
								!PreSkinMorphTangentZDelta[v].IsNearlyZero(1.0e-5f))
							{
								const FVector3f MorphedN = (LocalN3f + PreSkinMorphTangentZDelta[v]).GetSafeNormal();
								if (!MorphedN.IsNearlyZero())
								{
									LocalN3f = MorphedN;
									const FVector3f OrthoT = (LocalT3f - LocalN3f * FVector3f::DotProduct(LocalT3f, LocalN3f)).GetSafeNormal();
									if (!OrthoT.IsNearlyZero())
									{
										LocalT3f = OrthoT;
									}
								}
							}
							if (bUsedSkinned && bVertInActiveSection)
							{
								const FSkelMeshRenderSection& Sec = LODData.RenderSections[SecIdx];
								FVector3f SkinnedN = FVector3f::ZeroVector;
								FVector3f SkinnedT = FVector3f::ZeroVector;
								for (int32 inf = 0; inf < MaxInf; ++inf)
								{
									const uint16 RawW = SW->GetBoneWeight(v, inf);
									if (RawW == 0) continue;
									const float W = static_cast<float>(RawW) / 65535.0f;
									const uint32 LocBone = SW->GetBoneIndex(v, inf);
									if (Sec.BoneMap.IsValidIndex(static_cast<int32>(LocBone)))
									{
										const FBoneIndexType RefBone = Sec.BoneMap[LocBone];
										if (RefToLocals.IsValidIndex(RefBone))
										{
											SkinnedN += RefToLocals[RefBone].TransformVector(LocalN3f) * W;
											SkinnedT += RefToLocals[RefBone].TransformVector(LocalT3f) * W;
										}
									}
								}
								if (!SkinnedN.IsNearlyZero()) LocalN3f = SkinnedN;
								if (!SkinnedT.IsNearlyZero()) LocalT3f = SkinnedT;
							}
							const FVector LocalN = FVector(LocalN3f).GetSafeNormal();
							if (!LocalN.IsNearlyZero())
							{
								WorldN = CompRot.RotateVector(LocalN * InvSafeScale).GetSafeNormal();
								HasValidNormal[v] = true;
							}
							const FVector LocalT = FVector(LocalT3f).GetSafeNormal();
							if (!LocalT.IsNearlyZero())
							{
								WorldT = CompRot.RotateVector(LocalT * CompScale).GetSafeNormal();
							}
						}

						// Apply UE 5.9 barycentric cloth wrap matching GpuSkinCacheComputeShader.usf:271-355
						// and SkeletalRenderGPUSkin.cpp:1160-1176 (cloth space -> ComponentRelativeTransform -> CompToWorld).
						if (bHasActiveClothSim && bVertInActiveSection)
						{
							const FSkelMeshRenderSection& Sec = LODData.RenderSections[SecIdx];
							if (Sec.HasClothingData() && Sec.NumVertices > 0)
							{
								if (const FClothSimulData* ClothSimData = ClothSimulDataMap.Find(Sec.CorrespondClothAssetIndex);
									ClothSimData &&
									!ClothSimData->Positions.IsEmpty() &&
									ClothSimData->Positions.Num() == ClothSimData->Normals.Num() &&
									ClothSimData->LODIndex != INDEX_NONE &&
									ClothSimData->LODIndex <= RenderLod)
								{
									const int32 ClothLODBias = RenderLod - ClothSimData->LODIndex;
									if (Sec.ClothMappingDataLODs.IsValidIndex(ClothLODBias))
									{
										const TArray<FMeshToMeshVertData>& Mapping = Sec.ClothMappingDataLODs[ClothLODBias];
										const uint32 NumMapWeights = static_cast<uint32>(Mapping.Num());
										const uint32 SecLocalV = v - Sec.BaseVertexIndex;
										if (SecLocalV < Sec.NumVertices && NumMapWeights >= Sec.NumVertices && (NumMapWeights % Sec.NumVertices) == 0)
										{
											const uint32 NumClothInf = NumMapWeights / Sec.NumVertices;
											FVector AccSimPos = FVector::ZeroVector;
											FVector AccNormPos = FVector::ZeroVector;
											FVector AccTanPos = FVector::ZeroVector;
											double SumWeights = 0.0;
											double ClothWeightSum = 0.0;
											int32 ValidClothInf = 0;

											for (uint32 ci = 0; ci < NumClothInf; ++ci)
											{
												const FMeshToMeshVertData& Entry = Mapping[SecLocalV * NumClothInf + ci];
												if (Entry.SourceMeshVertIndices[3] >= 0xFFFF) continue;
												const int32 I0 = static_cast<int32>(Entry.SourceMeshVertIndices[0]);
												const int32 I1 = static_cast<int32>(Entry.SourceMeshVertIndices[1]);
												const int32 I2 = static_cast<int32>(Entry.SourceMeshVertIndices[2]);
												if (!ClothSimData->Positions.IsValidIndex(I0) ||
													!ClothSimData->Positions.IsValidIndex(I1) ||
													!ClothSimData->Positions.IsValidIndex(I2))
												{
													continue;
												}

												const FVector A(ClothSimData->Positions[I0]);
												const FVector B(ClothSimData->Positions[I1]);
												const FVector C(ClothSimData->Positions[I2]);
												const FVector NA(ClothSimData->Normals[I0]);
												const FVector NB(ClothSimData->Normals[I1]);
												const FVector NC(ClothSimData->Normals[I2]);

												const double W = (NumClothInf > 1) ? static_cast<double>(Entry.Weight) : 1.0;
												const double VertBlend = static_cast<double>(ClothBlendWeight) *
													(1.0 - (static_cast<double>(Entry.SourceMeshVertIndices[3]) / 65535.0));
												ClothWeightSum += VertBlend;
												SumWeights += W;
												++ValidClothInf;

												const double PosW = static_cast<double>(Entry.PositionBaryCoordsAndDist.W);
												const double BaryX = static_cast<double>(Entry.PositionBaryCoordsAndDist.X);
												const double BaryY = static_cast<double>(Entry.PositionBaryCoordsAndDist.Y);
												const double BaryZ = 1.0 - BaryX - BaryY;
												const FVector SimP =
													BaryX * (A + NA * (PosW * WorldScaleAbs.X)) +
													BaryY * (B + NB * (PosW * WorldScaleAbs.Y)) +
													BaryZ * (C + NC * (PosW * WorldScaleAbs.Z));
												AccSimPos += W * SimP;

												const double NormW = static_cast<double>(Entry.NormalBaryCoordsAndDist.W);
												const FVector NormP =
													static_cast<double>(Entry.NormalBaryCoordsAndDist.X) * (A + NA * (NormW * WorldScaleAbs.X)) +
													static_cast<double>(Entry.NormalBaryCoordsAndDist.Y) * (B + NB * (NormW * WorldScaleAbs.Y)) +
													static_cast<double>(Entry.NormalBaryCoordsAndDist.Z) * (C + NC * (NormW * WorldScaleAbs.Z));
												AccNormPos += W * NormP;

												const double TanW = static_cast<double>(Entry.TangentBaryCoordsAndDist.W);
												const FVector TanP =
													static_cast<double>(Entry.TangentBaryCoordsAndDist.X) * (A + NA * (TanW * WorldScaleAbs.X)) +
													static_cast<double>(Entry.TangentBaryCoordsAndDist.Y) * (B + NB * (TanW * WorldScaleAbs.Y)) +
													static_cast<double>(Entry.TangentBaryCoordsAndDist.Z) * (C + NC * (TanW * WorldScaleAbs.Z));
												AccTanPos += W * TanP;
											}

											if (ValidClothInf > 0 && SumWeights > 1.0e-4)
											{
												const double InvW = 1.0 / SumWeights;
												const FVector SimPosCloth = AccSimPos * InvW;
												const FVector SimPosLocal = ClothSimData->ComponentRelativeTransform.TransformPosition(SimPosCloth);
												const FVector SimPosW = CompToWorld.TransformPosition(SimPosLocal);
												const double Alpha = FMath::Clamp(
													(NumClothInf > 1) ? (ClothWeightSum / static_cast<double>(NumClothInf)) : ClothWeightSum,
													0.0, 1.0);
												if (!SimPosW.ContainsNaN() && Alpha > 1.0e-4)
												{
													WorldP = FMath::Lerp(WorldP, SimPosW, Alpha);
													const FVector ClothSpaceN = ((AccNormPos * InvW) - SimPosCloth).GetSafeNormal();
													if (!ClothSpaceN.IsNearlyZero() && !ClothSpaceN.ContainsNaN())
													{
														const FVector LocalClothN = ClothSimData->ComponentRelativeTransform.TransformVector(ClothSpaceN).GetSafeNormal();
														const FVector ClothN = CompRot.RotateVector(LocalClothN * InvSafeScale).GetSafeNormal();
														if (!ClothN.IsNearlyZero() && !ClothN.ContainsNaN())
														{
															WorldN = HasValidNormal[v]
																? FMath::Lerp(WorldN, ClothN, Alpha).GetSafeNormal()
																: ClothN;
															HasValidNormal[v] = true;
														}
													}
													const FVector ClothSpaceT = ((AccTanPos * InvW) - SimPosCloth).GetSafeNormal();
													if (!ClothSpaceT.IsNearlyZero() && !ClothSpaceT.ContainsNaN())
													{
														const FVector LocalClothT = ClothSimData->ComponentRelativeTransform.TransformVector(ClothSpaceT).GetSafeNormal();
														const FVector ClothT = CompRot.RotateVector(LocalClothT * CompScale).GetSafeNormal();
														if (!ClothT.IsNearlyZero() && !ClothT.ContainsNaN())
														{
															WorldT = FMath::Lerp(WorldT, ClothT, Alpha).GetSafeNormal();
														}
													}
												}
											}
										}
									}
								}
							}
						}

						OutData.WorldPositions[v] = WorldP;
						OutData.WorldNormals[v] = WorldN;
						OutData.WorldTangents[v] = WorldT;
					}
					if (bHasCPUIdx)
					{
						LODData.MultiSizeIndexContainer.GetIndexBuffer(OutData.Indices);
						FixWindingIfMirrored(OutData.Indices, bCompMirrored);
					}
					RhiGuardsInternal::SynthesizeSmoothNormalsForMissingVertices(OutData, &HasValidNormal);
					if (OutData.WorldPositions.Num() > 0 && (OutData.Indices.Num() >= 3 || !bHasFallbackMD))
					{
						const int32 NumTris = OutData.Indices.Num() / 3;
						if (NumTris > 0 && bHasRenderSections)
						{
							const FSkeletalMeshLODInfo* LodInfoMat = SkelAssetCheck ? SkelAssetCheck->GetLODInfo(RenderLod) : nullptr;
							const TArray<int32>* LodMatMap = LodInfoMat ? &LodInfoMat->LODMaterialMap : nullptr;
							TBitArray<> TriTwoSided(false, NumTris);
							bool bAnySingleSided = false;
							for (int32 SecIdx = 0; SecIdx < LODData.RenderSections.Num(); ++SecIdx)
							{
								const FSkelMeshRenderSection& Sec = LODData.RenderSections[SecIdx];
								if (Sec.bDisabled || Sec.NumTriangles == 0) continue;
								const int32 MatIdx = (LodMatMap && LodMatMap->IsValidIndex(SecIdx) && (*LodMatMap)[SecIdx] >= 0)
									? (*LodMatMap)[SecIdx]
									: static_cast<int32>(Sec.MaterialIndex);
								UMaterialInterface* Mat = SkinnedComp->GetMaterial(MatIdx);
								const bool bTwoSided = (Mat != nullptr && Mat->IsTwoSided());
								if (!bTwoSided) bAnySingleSided = true;
								const int32 StartTri = static_cast<int32>(Sec.BaseIndex / 3u);
								const int32 EndTri = FMath::Min(StartTri + static_cast<int32>(Sec.NumTriangles), NumTris);
								for (int32 ti = FMath::Max(StartTri, 0); ti < EndTri; ++ti)
								{
									TriTwoSided[ti] = bTwoSided;
								}
							}
							if (bAnySingleSided)
							{
								OutData.bHasSingleSidedSections = true;
								OutData.TriangleTwoSidedMask = MoveTemp(TriTwoSided);
							}
						}
						return true;
					}
					OutData = FActualGpuMeshReadbackData();
				}
			}
			if (USkeletalMesh* SkelMesh = Cast<USkeletalMesh>(SkinnedComp->GetSkinnedAsset()))
			{
				if (bHasFallbackMD)
				{
					if (const FMeshDescription* MD = SkelMesh->GetMeshDescription(FallbackLod))
					{
						OutData.ActiveLOD = FallbackLod;
						OutData.bVerticesInRenderOrder = false;
						const TVertexAttributesConstRef<FVector3f> DescPos = MD->GetVertexPositions();
						FStaticMeshConstAttributes ConstAttribs(*MD);
						const TVertexInstanceAttributesConstRef<FVector3f> InstNormals = ConstAttribs.GetVertexInstanceNormals();
						const TVertexInstanceAttributesConstRef<FVector2f> InstUVs = ConstAttribs.GetVertexInstanceUVs();
						const bool bHasInstUV0 = InstUVs.IsValid() && InstUVs.GetNumChannels() > 0;
						const int32 MaxVID = MD->Vertices().GetArraySize();
						OutData.WorldPositions.Init(FVector::ZeroVector, MaxVID);
						OutData.WorldNormals.Init(FVector::UpVector, MaxVID);
						OutData.ValidSectionVertexMask.Init(false, MaxVID);
						TArray<bool> HasValidNormal;
						HasValidNormal.Init(false, MaxVID);
						for (const FVertexID VID : MD->Vertices().GetElementIDs())
						{
							OutData.WorldPositions[VID.GetValue()] = CompToWorld.TransformPosition(FVector(DescPos[VID]));
							OutData.ValidSectionVertexMask[VID.GetValue()] = true;
						}
						const TPolygonGroupAttributesConstRef<FName> PgSlots = ConstAttribs.GetPolygonGroupMaterialSlotNames();
						TMap<FPolygonGroupID, bool> PgTwoSided;
						for (const FPolygonGroupID PGID : MD->PolygonGroups().GetElementIDs())
						{
							int32 MatIdx = PGID.GetValue();
							if (PgSlots.IsValid())
							{
								const FName SlotName = PgSlots[PGID];
								const TArray<FSkeletalMaterial>& SkelMats = SkelMesh->GetMaterials();
								for (int32 m = 0; m < SkelMats.Num(); ++m)
								{
									if (SkelMats[m].MaterialSlotName == SlotName || SkelMats[m].ImportedMaterialSlotName == SlotName)
									{
										MatIdx = m;
										break;
									}
								}
							}
							UMaterialInterface* Mat = SkinnedComp->GetMaterial(MatIdx);
							PgTwoSided.Add(PGID, Mat != nullptr && Mat->IsTwoSided());
						}
						TBitArray<> TriTwoSided;
						bool bAnySingle = false;
						for (const FTriangleID TID : MD->Triangles().GetElementIDs())
						{
							const TArrayView<const FVertexInstanceID> TriInsts = MD->GetTriangleVertexInstances(TID);
							if (TriInsts.Num() == 3)
							{
								const bool bTriTwo = PgTwoSided.FindRef(MD->GetTrianglePolygonGroup(TID));
								if (!bTriTwo) bAnySingle = true;
								TriTwoSided.Add(bTriTwo);
								for (int32 c = 0; c < 3; ++c)
								{
									const int32 VIdx = MD->GetVertexInstanceVertex(TriInsts[c]).GetValue();
									if (InstNormals.IsValid() && OutData.WorldNormals.IsValidIndex(VIdx))
									{
										const FVector LocalN = FVector(InstNormals[TriInsts[c]]).GetSafeNormal();
										if (!LocalN.IsNearlyZero())
										{
											OutData.WorldNormals[VIdx] = CompRot.RotateVector(LocalN * InvSafeScale).GetSafeNormal();
											HasValidNormal[VIdx] = true;
										}
									}
									OutData.Indices.Add(static_cast<uint32>(VIdx));
									if (bHasInstUV0)
									{
										OutData.CornerUVs0.Add(InstUVs.Get(TriInsts[c], 0));
									}
								}
							}
						}
						FixWindingIfMirrored(OutData.Indices, bCompMirrored);
						if (bCompMirrored && OutData.CornerUVs0.Num() == OutData.Indices.Num())
						{
							for (int32 t = 0; t + 2 < OutData.CornerUVs0.Num(); t += 3)
							{
								Swap(OutData.CornerUVs0[t + 1], OutData.CornerUVs0[t + 2]);
							}
						}
						RhiGuardsInternal::SynthesizeSmoothNormalsForMissingVertices(OutData, &HasValidNormal);
						if (bAnySingle)
						{
							OutData.bHasSingleSidedSections = true;
							OutData.TriangleTwoSidedMask = MoveTemp(TriTwoSided);
						}
						return OutData.WorldPositions.Num() > 0 && OutData.Indices.Num() >= 3;
					}
				}
			}
			return false;
		}

		if (const UDynamicMeshComponent* DynComp = Cast<UDynamicMeshComponent>(PrimComp))
		{
			const UE::Geometry::FDynamicMesh3* DynMesh = DynComp->GetMesh();
			if (!DynMesh || DynMesh->VertexCount() == 0) return false;
			const int32 MaxVID = DynMesh->MaxVertexID();
			OutData.WorldPositions.Init(FVector::ZeroVector, MaxVID);
			OutData.WorldNormals.Init(FVector::UpVector, MaxVID);
			OutData.ValidSectionVertexMask.Init(false, MaxVID);
			TArray<bool> HasValidNormal;
			HasValidNormal.Init(false, MaxVID);
			for (int32 VID : DynMesh->VertexIndicesItr())
			{
				if (!OutData.WorldPositions.IsValidIndex(VID)) continue;
				OutData.WorldPositions[VID] = CompToWorld.TransformPosition(FVector(DynMesh->GetVertex(VID)));
				if (DynMesh->HasVertexNormals())
				{
					const FVector LocalN = FVector(DynMesh->GetVertexNormal(VID)).GetSafeNormal();
					if (!LocalN.IsNearlyZero())
					{
						OutData.WorldNormals[VID] = CompRot.RotateVector(LocalN * InvSafeScale).GetSafeNormal();
						HasValidNormal[VID] = true;
					}
				}
				OutData.ValidSectionVertexMask[VID] = true;
			}
			const UE::Geometry::FDynamicMeshMaterialAttribute* MatIDAttr =
				(DynMesh->HasAttributes() && DynMesh->Attributes()->HasMaterialID())
					? DynMesh->Attributes()->GetMaterialID()
					: nullptr;
			const int32 NumMats = FMath::Max(DynComp->GetNumMaterials(), 1);
			TArray<bool, TInlineAllocator<8>> MatSlotTwoSided;
			MatSlotTwoSided.SetNum(NumMats);
			for (int32 m = 0; m < NumMats; ++m)
			{
				UMaterialInterface* Mat = DynComp->GetMaterial(m);
				MatSlotTwoSided[m] = (Mat != nullptr && Mat->IsTwoSided());
			}
			TBitArray<> TriTwoSided;
			bool bAnySingle = false;
			for (int32 TID : DynMesh->TriangleIndicesItr())
			{
				const UE::Geometry::FIndex3i Tri = DynMesh->GetTriangle(TID);
				OutData.Indices.Add(static_cast<uint32>(Tri.A));
				OutData.Indices.Add(static_cast<uint32>(Tri.B));
				OutData.Indices.Add(static_cast<uint32>(Tri.C));
				const int32 MatIdx = MatIDAttr ? FMath::Clamp(MatIDAttr->GetValue(TID), 0, NumMats - 1) : 0;
				const bool bTriTwo = MatSlotTwoSided[MatIdx];
				if (!bTriTwo) bAnySingle = true;
				TriTwoSided.Add(bTriTwo);
			}
			FixWindingIfMirrored(OutData.Indices, bCompMirrored);
			RhiGuardsInternal::SynthesizeSmoothNormalsForMissingVertices(OutData, &HasValidNormal);
			if (bAnySingle)
			{
				OutData.bHasSingleSidedSections = true;
				OutData.TriangleTwoSidedMask = MoveTemp(TriTwoSided);
			}
			return OutData.WorldPositions.Num() > 0;
		}

		if (const UStaticMeshComponent* SMComp = Cast<UStaticMeshComponent>(PrimComp))
		{
			UStaticMesh* StaticMesh = SMComp->GetStaticMesh();
			if (!StaticMesh) return false;

			// Handle UInstancedStaticMeshComponent (and HISM/Foliage subclasses) via per-instance world transforms
			// so 0-instance ISMs don't emit a phantom origin mesh and populated ISMs match rendered instance placement.
			TArray<FTransform> InstanceWorldTransforms;
			if (const UInstancedStaticMeshComponent* ISMComp = Cast<UInstancedStaticMeshComponent>(SMComp))
			{
				const int32 NumInst = ISMComp->GetInstanceCount();
				if (NumInst <= 0) return false;
				constexpr int32 MaxExtractedIsmInstances = 4096;
				const int32 CapInst = FMath::Min(NumInst, MaxExtractedIsmInstances);
				InstanceWorldTransforms.Reserve(CapInst);
				for (int32 InstIdx = 0; InstIdx < CapInst; ++InstIdx)
				{
					FTransform InstXf = FTransform::Identity;
					if (ISMComp->GetInstanceTransform(InstIdx, InstXf, /*bWorldSpace=*/true) && !InstXf.ContainsNaN())
					{
						InstanceWorldTransforms.Add(InstXf);
					}
				}
				if (InstanceWorldTransforms.IsEmpty()) return false;
			}
			else
			{
				InstanceWorldTransforms.Add(CompToWorld);
			}

			const bool bHasValidSource0 = (StaticMesh->GetNumSourceModels() > 0 && StaticMesh->IsSourceModelValid(0));
			const FStaticMeshRenderData* RD = StaticMesh->GetRenderData();
			if (RD && RD->LODResources.Num() > 0 &&
				RD->LODResources[0].VertexBuffers.PositionVertexBuffer.GetNumVertices() > 0 &&
				RD->LODResources[0].VertexBuffers.PositionVertexBuffer.GetVertexData() != nullptr &&
				(!FPlatformProperties::RequiresCookedData() || IsRunningCommandlet() || RD->LODResources[0].VertexBuffers.PositionVertexBuffer.GetAllowCPUAccess()) &&
				(RD->LODResources[0].IndexBuffer.GetArrayView().Num() >= 3 || !bHasValidSource0))
			{
				const FStaticMeshLODResources& LOD0 = RD->LODResources[0];
				const uint32 NumV = LOD0.VertexBuffers.PositionVertexBuffer.GetNumVertices();
				const FStaticMeshVertexBuffer& SMVB = LOD0.VertexBuffers.StaticMeshVertexBuffer;
				const bool bHasTan = IsStaticMeshTangentsCPUAccessible(SMVB, NumV);
				const bool bHasUV0 = IsStaticMeshUVsCPUAccessible(SMVB, NumV);
				FIndexArrayView IdxView = LOD0.IndexBuffer.GetArrayView();
				const int32 NumIdx = IdxView.Num();

				constexpr uint64 MaxTotalReplicatedVerts = 4000000ull;
				constexpr uint64 MaxTotalReplicatedIndices = 12000000ull;
				const uint64 MaxByVerts = MaxTotalReplicatedVerts / FMath::Max<uint64>(NumV, 1ull);
				const uint64 MaxByIdx = MaxTotalReplicatedIndices / FMath::Max<uint64>(static_cast<uint64>(FMath::Max(NumIdx, 1)), 1ull);
				const int32 EmitInstances = FMath::Clamp(
					static_cast<int32>(FMath::Min<uint64>(FMath::Min(MaxByVerts, MaxByIdx), static_cast<uint64>(MAX_int32))),
					1,
					InstanceWorldTransforms.Num());
				const uint32 TotalV = NumV * static_cast<uint32>(EmitInstances);
				OutData.WorldPositions.SetNumUninitialized(TotalV);
				OutData.WorldNormals.Init(FVector::UpVector, TotalV);
				OutData.WorldTangents.Init(FVector::RightVector, TotalV);
				OutData.WorldBinormalSigns.Init(1.0f, TotalV);
				OutData.ValidSectionVertexMask.Init(true, TotalV);
				if (bHasUV0)
				{
					OutData.UVs0.SetNumUninitialized(TotalV);
				}
				const int64 ReserveIdxCount = static_cast<int64>(FMath::Max(NumIdx, 0)) * static_cast<int64>(EmitInstances);
				OutData.Indices.Reserve(static_cast<int32>(FMath::Min<int64>(ReserveIdxCount, static_cast<int64>(MAX_int32))));
				TArray<bool> HasValidNormal;
				HasValidNormal.Init(false, TotalV);

				for (int32 InstIdx = 0; InstIdx < EmitInstances; ++InstIdx)
				{
					const FTransform& InstXf = InstanceWorldTransforms[InstIdx];
					const FVector InstScale = InstXf.GetScale3D();
					const FQuat InstRot = InstXf.GetRotation();
					const FVector InvInstScale(
						FMath::Abs(InstScale.X) > 1.0e-5 ? (1.0 / InstScale.X) : 1.0,
						FMath::Abs(InstScale.Y) > 1.0e-5 ? (1.0 / InstScale.Y) : 1.0,
						FMath::Abs(InstScale.Z) > 1.0e-5 ? (1.0 / InstScale.Z) : 1.0);
					const bool bInstMirrored = ((InstScale.X * InstScale.Y * InstScale.Z) < 0.0);
					const uint32 BaseV = static_cast<uint32>(InstIdx) * NumV;

					for (uint32 v = 0; v < NumV; ++v)
					{
						const uint32 DstV = BaseV + v;
						OutData.WorldPositions[DstV] = InstXf.TransformPosition(FVector(LOD0.VertexBuffers.PositionVertexBuffer.VertexPosition(v)));
						OutData.WorldBinormalSigns[DstV] = bInstMirrored ? -1.0f : 1.0f;
						if (bHasUV0)
						{
							OutData.UVs0[DstV] = SMVB.GetVertexUV(v, 0);
						}
						if (bHasTan)
						{
							const FVector4f RawTanZ4 = SMVB.VertexTangentZ(v);
							const FVector LocalN = FVector(RawTanZ4.X, RawTanZ4.Y, RawTanZ4.Z).GetSafeNormal();
							if (!LocalN.IsNearlyZero())
							{
								OutData.WorldNormals[DstV] = InstRot.RotateVector(LocalN * InvInstScale).GetSafeNormal();
								HasValidNormal[DstV] = true;
							}
							const FVector LocalT = FVector(SMVB.VertexTangentX(v)).GetSafeNormal();
							if (!LocalT.IsNearlyZero())
							{
								OutData.WorldTangents[DstV] = InstRot.RotateVector(LocalT * InstScale).GetSafeNormal();
							}
							OutData.WorldBinormalSigns[DstV] = ((RawTanZ4.W < 0.0f) ? -1.0f : 1.0f) * (bInstMirrored ? -1.0f : 1.0f);
						}
					}
					const int32 TriBaseIdx = OutData.Indices.Num();
					for (int32 i = 0; i < NumIdx; ++i)
					{
						OutData.Indices.Add(BaseV + IdxView[i]);
					}
					if (bInstMirrored)
					{
						for (int32 i = TriBaseIdx; i + 2 < OutData.Indices.Num(); i += 3)
						{
							Swap(OutData.Indices[i + 1], OutData.Indices[i + 2]);
						}
					}
				}
				RhiGuardsInternal::SynthesizeSmoothNormalsForMissingVertices(OutData, &HasValidNormal);
				{
					const int32 PerInstTris = NumIdx / 3;
					const int32 TotalTris = OutData.Indices.Num() / 3;
					if (PerInstTris > 0 && TotalTris > 0 && LOD0.Sections.Num() > 0)
					{
						TBitArray<> TriTwoSided(false, TotalTris);
						bool bAnySingleSided = false;
						for (const FStaticMeshSection& Sec : LOD0.Sections)
						{
							if (Sec.NumTriangles == 0) continue;
							UMaterialInterface* Mat = SMComp->GetMaterial(Sec.MaterialIndex);
							const bool bTwoSided = (Mat != nullptr && Mat->IsTwoSided());
							if (!bTwoSided) bAnySingleSided = true;
							const int32 StartTri = static_cast<int32>(Sec.FirstIndex / 3u);
							const int32 EndTri = FMath::Min(StartTri + static_cast<int32>(Sec.NumTriangles), PerInstTris);
							for (int32 InstIdx = 0; InstIdx < EmitInstances; ++InstIdx)
							{
								const int32 BaseTri = InstIdx * PerInstTris;
								for (int32 ti = FMath::Max(StartTri, 0); ti < EndTri && (BaseTri + ti) < TotalTris; ++ti)
								{
									TriTwoSided[BaseTri + ti] = bTwoSided;
								}
							}
						}
						if (bAnySingleSided)
						{
							OutData.bHasSingleSidedSections = true;
							OutData.TriangleTwoSidedMask = MoveTemp(TriTwoSided);
						}
					}
				}
				return OutData.WorldPositions.Num() > 0;
			}
			if (StaticMesh->GetNumSourceModels() > 0 && StaticMesh->IsSourceModelValid(0))
			{
				if (const FMeshDescription* MD = StaticMesh->GetMeshDescription(0))
				{
					if (!MD->IsEmpty())
					{
						OutData.bVerticesInRenderOrder = false;
						const FVector BuildScaleD(StaticMesh->GetSourceModel(0).BuildSettings.BuildScale3D);
						const FVector3f BuildScale3f(BuildScaleD);
						const TVertexAttributesConstRef<FVector3f> DescPos = MD->GetVertexPositions();
						FStaticMeshConstAttributes ConstAttribs(*MD);
						const TVertexInstanceAttributesConstRef<FVector3f> InstNormals = ConstAttribs.GetVertexInstanceNormals();
						const TVertexInstanceAttributesConstRef<FVector2f> InstUVs = ConstAttribs.GetVertexInstanceUVs();
						const bool bHasInstUV0 = InstUVs.IsValid() && InstUVs.GetNumChannels() > 0;
						const int32 MaxVID = MD->Vertices().GetArraySize();
						if (MaxVID <= 0) return false;

						constexpr uint64 MaxTotalReplicatedVerts = 4000000ull;
						constexpr uint64 MaxTotalReplicatedIndices = 12000000ull;
						const uint64 PerInstIdx = static_cast<uint64>(FMath::Max<int32>(MD->Triangles().Num(), 1)) * 3ull;
						const uint64 MaxByVerts = MaxTotalReplicatedVerts / FMath::Max<uint64>(static_cast<uint64>(MaxVID), 1ull);
						const uint64 MaxByIdx = MaxTotalReplicatedIndices / FMath::Max<uint64>(PerInstIdx, 1ull);
						const int32 EmitInstances = FMath::Clamp(
							static_cast<int32>(FMath::Min<uint64>(FMath::Min(MaxByVerts, MaxByIdx), static_cast<uint64>(MAX_int32))),
							1,
							InstanceWorldTransforms.Num());
						const int32 TotalV = MaxVID * EmitInstances;
						OutData.WorldPositions.Init(FVector::ZeroVector, TotalV);
						OutData.WorldNormals.Init(FVector::UpVector, TotalV);
						OutData.ValidSectionVertexMask.Init(false, TotalV);
						const int64 ReserveMdIdxCount = static_cast<int64>(PerInstIdx) * static_cast<int64>(EmitInstances);
						OutData.Indices.Reserve(static_cast<int32>(FMath::Min<int64>(ReserveMdIdxCount, static_cast<int64>(MAX_int32))));
						TArray<bool> HasValidNormal;
						HasValidNormal.Init(false, TotalV);

						const TPolygonGroupAttributesConstRef<FName> PgSlots = ConstAttribs.GetPolygonGroupMaterialSlotNames();
						TMap<FPolygonGroupID, bool> PgTwoSided;
						for (const FPolygonGroupID PGID : MD->PolygonGroups().GetElementIDs())
						{
							int32 MatIdx = PGID.GetValue();
							if (PgSlots.IsValid())
							{
								const FName SlotName = PgSlots[PGID];
								const TArray<FStaticMaterial>& StaticMats = StaticMesh->GetStaticMaterials();
								for (int32 m = 0; m < StaticMats.Num(); ++m)
								{
									if (StaticMats[m].MaterialSlotName == SlotName || StaticMats[m].ImportedMaterialSlotName == SlotName)
									{
										MatIdx = m;
										break;
									}
								}
							}
							UMaterialInterface* Mat = SMComp->GetMaterial(MatIdx);
							PgTwoSided.Add(PGID, Mat != nullptr && Mat->IsTwoSided());
						}
						TBitArray<> TriTwoSided;
						bool bAnySingle = false;

						for (int32 InstIdx = 0; InstIdx < EmitInstances; ++InstIdx)
						{
							const FTransform& InstXf = InstanceWorldTransforms[InstIdx];
							const FVector InstScale = InstXf.GetScale3D();
							const FQuat InstRot = InstXf.GetRotation();
							const FVector CombinedScale = InstScale * BuildScaleD;
							const FVector InvCombinedScale(
								FMath::Abs(CombinedScale.X) > 1.0e-5 ? (1.0 / CombinedScale.X) : 1.0,
								FMath::Abs(CombinedScale.Y) > 1.0e-5 ? (1.0 / CombinedScale.Y) : 1.0,
								FMath::Abs(CombinedScale.Z) > 1.0e-5 ? (1.0 / CombinedScale.Z) : 1.0);
							const bool bCombinedMirrored = ((CombinedScale.X * CombinedScale.Y * CombinedScale.Z) < 0.0);
							const int32 BaseV = InstIdx * MaxVID;

							for (const FVertexID VID : MD->Vertices().GetElementIDs())
							{
								const int32 DstV = BaseV + VID.GetValue();
								OutData.WorldPositions[DstV] = InstXf.TransformPosition(FVector(DescPos[VID] * BuildScale3f));
								OutData.ValidSectionVertexMask[DstV] = true;
							}
							const int32 TriBaseIdx = OutData.Indices.Num();
							for (const FTriangleID TID : MD->Triangles().GetElementIDs())
							{
								const TArrayView<const FVertexInstanceID> TriInsts = MD->GetTriangleVertexInstances(TID);
								if (TriInsts.Num() == 3)
								{
									const bool bTriTwo = PgTwoSided.FindRef(MD->GetTrianglePolygonGroup(TID));
									if (!bTriTwo) bAnySingle = true;
									TriTwoSided.Add(bTriTwo);
									for (int32 c = 0; c < 3; ++c)
									{
										const int32 DstV = BaseV + MD->GetVertexInstanceVertex(TriInsts[c]).GetValue();
										if (InstNormals.IsValid() && OutData.WorldNormals.IsValidIndex(DstV))
										{
											const FVector LocalN = FVector(InstNormals[TriInsts[c]]).GetSafeNormal();
											if (!LocalN.IsNearlyZero())
											{
												OutData.WorldNormals[DstV] = InstRot.RotateVector(LocalN * InvCombinedScale).GetSafeNormal();
												HasValidNormal[DstV] = true;
											}
										}
										OutData.Indices.Add(static_cast<uint32>(DstV));
										if (bHasInstUV0)
										{
											OutData.CornerUVs0.Add(InstUVs.Get(TriInsts[c], 0));
										}
									}
								}
							}
							if (bCombinedMirrored)
							{
								for (int32 i = TriBaseIdx; i + 2 < OutData.Indices.Num(); i += 3)
								{
									Swap(OutData.Indices[i + 1], OutData.Indices[i + 2]);
									if (OutData.CornerUVs0.Num() == OutData.Indices.Num())
									{
										Swap(OutData.CornerUVs0[i + 1], OutData.CornerUVs0[i + 2]);
									}
								}
							}
						}
						RhiGuardsInternal::SynthesizeSmoothNormalsForMissingVertices(OutData, &HasValidNormal);
						if (bAnySingle)
						{
							OutData.bHasSingleSidedSections = true;
							OutData.TriangleTwoSidedMask = MoveTemp(TriTwoSided);
						}
						return OutData.WorldPositions.Num() > 0;
					}
				}
			}
			return false;
		}

#if ADO_WITH_GEOMETRY_COLLECTION
		if (UGeometryCollectionComponent* GCComp = Cast<UGeometryCollectionComponent>(PrimComp))
		{
			const UGeometryCollection* RestGC = GCComp->GetRestCollection();
			const FGeometryCollection* Collection = RestGC ? const_cast<UGeometryCollection*>(RestGC)->GetGeometryCollection().Get() : nullptr;
			if (!Collection || Collection->Vertex.Num() == 0) return false;
			const TArray<FTransform3f>& LiveCST = GCComp->GetComponentSpaceTransforms3f();
			const int32 NumVerts = Collection->Vertex.Num();
			OutData.WorldPositions.Init(FVector::ZeroVector, NumVerts);
			OutData.WorldNormals.Init(FVector::UpVector, NumVerts);
			OutData.ValidSectionVertexMask.Init(false, NumVerts);
			TArray<bool> HasValidNormal;
			HasValidNormal.Init(false, NumVerts);

			TArray<bool> VertMirrored;
			VertMirrored.Init(false, NumVerts);
			const int32 NumGeoms = Collection->NumElements(FGeometryCollection::GeometryGroup);
			for (int32 g = 0; g < NumGeoms; ++g)
			{
				const int32 BoneIdx = Collection->TransformIndex[g];
				if (!Collection->Transform.IsValidIndex(BoneIdx)) continue;
				const FTransform BoneCompXf = LiveCST.IsValidIndex(BoneIdx)
					? FTransform(LiveCST[BoneIdx])
					: GeometryCollectionAlgo::GlobalMatrix(Collection->Transform, Collection->Parent, BoneIdx);
				const FTransform BoneWorldXf = BoneCompXf * CompToWorld;
				const FVector BoneScale = BoneWorldXf.GetScale3D();
				const FVector InvBoneScale(
					FMath::Abs(BoneScale.X) > 1.0e-5 ? (1.0 / BoneScale.X) : 1.0,
					FMath::Abs(BoneScale.Y) > 1.0e-5 ? (1.0 / BoneScale.Y) : 1.0,
					FMath::Abs(BoneScale.Z) > 1.0e-5 ? (1.0 / BoneScale.Z) : 1.0);
				const FQuat BoneRot = BoneWorldXf.GetRotation();
				const bool bBoneMirrored = (BoneWorldXf.GetDeterminant() < 0.0);
				const int32 VStart = FMath::Max(Collection->VertexStart[g], 0);
				const int32 VCount = FMath::Max(Collection->VertexCount[g], 0);
				for (int32 v = VStart; v < VStart + VCount && v < NumVerts; ++v)
				{
					OutData.WorldPositions[v] = BoneWorldXf.TransformPosition(FVector(Collection->Vertex[v]));
					if (Collection->Normal.IsValidIndex(v))
					{
						const FVector LocalN = FVector(Collection->Normal[v]).GetSafeNormal();
						if (!LocalN.IsNearlyZero())
						{
							OutData.WorldNormals[v] = BoneRot.RotateVector(LocalN * InvBoneScale).GetSafeNormal();
							HasValidNormal[v] = true;
						}
					}
					OutData.ValidSectionVertexMask[v] = true;
					VertMirrored[v] = bBoneMirrored;
				}
			}
			const int32 NumFaces = Collection->Indices.Num();
			OutData.Indices.Reserve(NumFaces * 3);
			for (int32 f = 0; f < NumFaces; ++f)
			{
				if (Collection->Visible.IsValidIndex(f) && !Collection->Visible[f]) continue;
				const FIntVector& Tri = Collection->Indices[f];
				const bool bFlipTri = VertMirrored.IsValidIndex(Tri.X) && VertMirrored[Tri.X];
				OutData.Indices.Add(static_cast<uint32>(Tri.X));
				OutData.Indices.Add(static_cast<uint32>(bFlipTri ? Tri.Z : Tri.Y));
				OutData.Indices.Add(static_cast<uint32>(bFlipTri ? Tri.Y : Tri.Z));
			}
			RhiGuardsInternal::SynthesizeSmoothNormalsForMissingVertices(OutData, &HasValidNormal);
			return OutData.WorldPositions.Num() > 0;
		}
#endif

		return false;
	}

	double EvaluateTiltInvariantAnnularBaselineCm(const TArray<FVector>& SamplesUVW)
	{
		if (SamplesUVW.Num() == 0) return 0.0;
		if (SamplesUVW.Num() < 6)
		{
			double Sum = 0.0;
			for (const FVector& S : SamplesUVW) Sum += S.Z;
			return Sum / static_cast<double>(SamplesUVW.Num());
		}

		double N = static_cast<double>(SamplesUVW.Num());
		double Su = 0.0, Sv = 0.0, Suu = 0.0, Suv = 0.0, Svv = 0.0;
		double Sh = 0.0, Suh = 0.0, Svh = 0.0;
		for (const FVector& S : SamplesUVW)
		{
			Su += S.X; Sv += S.Y;
			Suu += S.X * S.X; Suv += S.X * S.Y; Svv += S.Y * S.Y;
			Sh += S.Z; Suh += S.X * S.Z; Svh += S.Y * S.Z;
		}
		Suu += 1.0e-4;
		Svv += 1.0e-4;
		const double Det = N * (Suu * Svv - Suv * Suv) - Su * (Su * Svv - Suv * Sv) + Sv * (Su * Suv - Suu * Sv);
		if (FMath::Abs(Det) < 1.0e-7) return Sh / N;
		const double DetA = Sh * (Suu * Svv - Suv * Suv) - Su * (Suh * Svv - Suv * Svh) + Sv * (Suh * Suv - Suu * Svh);
		return DetA / Det;
	}

	int32 ClassifyComponentLayerRank(UPrimitiveComponent* Comp)
	{
		if (!Comp) return 0;

		auto ClassifyNameString = [](const FString& RawName) -> int32
		{
			if (RawName.IsEmpty()) return INDEX_NONE;
			const FString Name = RawName.ToLower();
			TArray<FString> NameTokens;
			RhiGuardsInternal::ExtractIdentifierTokens(RawName, NameTokens);

			if (Name.Contains(TEXT("helmet")) || Name.Contains(TEXT("headgear")) ||
				RhiGuardsInternal::HasAnyIdentifierToken(NameTokens, { TEXT("hood"), TEXT("hoods"), TEXT("plate"), TEXT("plates"), TEXT("breastplate"), TEXT("backplate") }) ||
				Name.Contains(TEXT("armor")) || Name.Contains(TEXT("armour")) ||
				Name.Contains(TEXT("pauldron")) || Name.Contains(TEXT("gauntlet")) || Name.Contains(TEXT("greave")) ||
				Name.Contains(TEXT("bracer")) || Name.Contains(TEXT("vambrace")) || Name.Contains(TEXT("cuirass")) ||
				Name.Contains(TEXT("belt")) || Name.Contains(TEXT("shield")))
			{
				return 3;
			}
			if (RhiGuardsInternal::HasAnyIdentifierToken(NameTokens, {
					TEXT("bra"), TEXT("bras"), TEXT("bralette"), TEXT("under"), TEXT("underwear"), TEXT("undershirt"), TEXT("underlayer"),
					TEXT("brief"), TEXT("briefs"), TEXT("panty"), TEXT("panties"),
					TEXT("boxer"), TEXT("boxers"), TEXT("thong") }) ||
				Name.Contains(TEXT("lingerie")) || Name.Contains(TEXT("bikini")))
			{
				return 1;
			}
			if (Name.Contains(TEXT("shirt")) ||
				RhiGuardsInternal::HasAnyIdentifierToken(NameTokens, { TEXT("top"), TEXT("tops"), TEXT("sock"), TEXT("socks"), TEXT("hat"), TEXT("hats") }) ||
				Name.Contains(TEXT("dress")) || Name.Contains(TEXT("skirt")) || Name.Contains(TEXT("jacket")) ||
				Name.Contains(TEXT("coat")) || Name.Contains(TEXT("outfit")) || Name.Contains(TEXT("garment")) ||
				Name.Contains(TEXT("cloth")) || Name.Contains(TEXT("pants")) || Name.Contains(TEXT("shorts")) ||
				Name.Contains(TEXT("corset")) || Name.Contains(TEXT("tunic")) || Name.Contains(TEXT("robe")) ||
				Name.Contains(TEXT("suit")) || Name.Contains(TEXT("glove")) || Name.Contains(TEXT("boot")) ||
				Name.Contains(TEXT("shoe")) || Name.Contains(TEXT("legging")) || Name.Contains(TEXT("tights")) ||
				Name.Contains(TEXT("stocking")) || Name.Contains(TEXT("footwear")) || Name.Contains(TEXT("sleeve")) ||
				Name.Contains(TEXT("warmer")) || Name.Contains(TEXT("armband")) || Name.Contains(TEXT("legwrap")) ||
				Name.Contains(TEXT("handwrap")) || Name.Contains(TEXT("headband")) || Name.Contains(TEXT("necklace")) ||
				Name.Contains(TEXT("choker")) || Name.Contains(TEXT("scarf")) || Name.Contains(TEXT("cape")) ||
				Name.Contains(TEXT("cloak")) || Name.Contains(TEXT("mantle")) || Name.Contains(TEXT("vest")) ||
				Name.Contains(TEXT("hoodie")) || Name.Contains(TEXT("sweater")) || Name.Contains(TEXT("jeans")) ||
				Name.Contains(TEXT("trouser")) || Name.Contains(TEXT("beanie")) || Name.Contains(TEXT("mask")) ||
				Name.Contains(TEXT("glasses")) || Name.Contains(TEXT("bodice")) || Name.Contains(TEXT("gown")) ||
				Name.Contains(TEXT("tabard")) || Name.Contains(TEXT("chemise")) || Name.Contains(TEXT("doublet")) ||
				Name.Contains(TEXT("apron")) || Name.Contains(TEXT("kilt")) || Name.Contains(TEXT("shawl")) ||
				Name.Contains(TEXT("blouse")) || Name.Contains(TEXT("cardigan")) || Name.Contains(TEXT("poncho")) ||
				Name.Contains(TEXT("kimono")) || Name.Contains(TEXT("sarong")) || Name.Contains(TEXT("leotard")) ||
				Name.Contains(TEXT("jumpsuit")) || Name.Contains(TEXT("overalls")))
			{
				return 2;
			}
			// Match modular body-part skin & interior anatomy followers (Head/Face/Eyes/Teeth/Tongue/etc.) on whole
			// identifier/CamelCase tokens only so outer garments (Leggings, Armour, Armband, Charm) never misclassify as skin
			// and interior MetaHuman anatomy followers never misclassify as outer garments via LeaderPose fallback.
			if (RhiGuardsInternal::HasAnyIdentifierToken(NameTokens, {
				TEXT("body"), TEXT("head"), TEXT("face"), TEXT("neck"),
				TEXT("hand"), TEXT("hands"), TEXT("arm"), TEXT("arms"),
				TEXT("forearm"), TEXT("forearms"), TEXT("torso"), TEXT("chest"),
				TEXT("leg"), TEXT("legs"), TEXT("thigh"), TEXT("thighs"),
				TEXT("feet"), TEXT("foot"), TEXT("skin"), TEXT("nude"), TEXT("flesh"),
				TEXT("eye"), TEXT("eyes"), TEXT("eyelash"), TEXT("eyelashes"),
				TEXT("eyebrow"), TEXT("eyebrows"), TEXT("teeth"), TEXT("tooth"),
				TEXT("tongue"), TEXT("cartilage"), TEXT("scalp"), TEXT("pelvis"),
				TEXT("saliva"), TEXT("tearline"), TEXT("caruncle"), TEXT("lacrimal") }))
			{
				return 0;
			}
			return INDEX_NONE;
		};

		// Priority 1: Explicit component name (preserves multi-component single-actor hierarchy overrides),
		// skipping generic UE default UChaosClothComponent class names (e.g. ChaosClothComponent0 / ChaosCloth_0)
		// so they fall through to Priority 2 (asset name, e.g. CA_LaceBra vs CA_PlateArmor) and Priority 3 (child actor).
		auto IsGenericChaosClothCompName = [](const FString& CompName) -> bool
		{
			const FString Lower = CompName.ToLower();
			FString Tail;
			if (Lower.StartsWith(TEXT("chaosclothcomponent")))
			{
				Tail = Lower.Mid(19);
			}
			else if (Lower.StartsWith(TEXT("chaoscloth")))
			{
				Tail = Lower.Mid(10);
			}
			else
			{
				return false;
			}
			for (TCHAR Ch : Tail)
			{
				if (Ch != TEXT('_') && !FChar::IsDigit(Ch))
				{
					return false;
				}
			}
			return true;
		};
		if (!IsGenericChaosClothCompName(Comp->GetName()))
		{
			const int32 CompRank = ClassifyNameString(Comp->GetName());
			if (CompRank != INDEX_NONE) return CompRank;
		}

		// Priority 2: Underlying mesh asset name (e.g. SKM_StoneGolem_ChestArmor / SM_Helmet on StaticMeshActor/SkeletalMeshActor)
		if (const USkinnedMeshComponent* Skinned = Cast<USkinnedMeshComponent>(Comp))
		{
			if (const USkinnedAsset* SkAsset = Skinned->GetSkinnedAsset())
			{
				const int32 AssetRank = ClassifyNameString(SkAsset->GetName());
				if (AssetRank != INDEX_NONE) return AssetRank;
			}
		}
		else if (const UStaticMeshComponent* StaticC = Cast<UStaticMeshComponent>(Comp))
		{
			if (const UStaticMesh* SM = StaticC->GetStaticMesh())
			{
				const int32 AssetRank = ClassifyNameString(SM->GetName());
				if (AssetRank != INDEX_NONE) return AssetRank;
			}
		}

		// Priority 3: Attached child actor label/name ONLY (e.g. StaticMeshActor/SkeletalMeshActor modular child
		// attachments whose default component name is generic "StaticMeshComponent0" / "SkeletalMeshComponent0").
		// Never classify a root multi-component actor's components from the root actor's own name (e.g. "BP_ArmorKnight"
		// would falsely promote base CharacterMesh0 to rank 3, or "BP_FemaleBody" would demote LeaderPose garments to rank 0!).
		if (AActor* Owner = Comp->GetOwner(); Owner && Owner->GetAttachParentActor() != nullptr)
		{
#if WITH_EDITOR
			const int32 LabelRank = ClassifyNameString(Owner->GetActorLabel());
			if (LabelRank != INDEX_NONE) return LabelRank;
#endif
			const int32 OwnerRank = ClassifyNameString(Owner->GetName());
			if (OwnerRank != INDEX_NONE) return OwnerRank;
		}

		if (IsChaosClothComponent(Comp))
		{
			return 2;
		}
		if (USkinnedMeshComponent* Skinned = Cast<USkinnedMeshComponent>(Comp))
		{
			if (Skinned->LeaderPoseComponent.IsValid()) return 2;
		}
		return 0;
	}

	void ExpandShowOnlyComponentsForGeometryCollections(
		UWorld* World,
		const TArray<UPrimitiveComponent*>& InComps,
		TArray<UPrimitiveComponent*>& OutExpandedComps,
		bool bIncludeTransientGcActors)
	{
		OutExpandedComps.Reset(InComps.Num());
#if ADO_WITH_GEOMETRY_COLLECTION
		bool bHasGeometryCollection = false;
		TSet<ULevel*> GcLevels;
#else
		(void)World;
		(void)bIncludeTransientGcActors;
#endif
		for (UPrimitiveComponent* C : InComps)
		{
			if (!C) continue;
			OutExpandedComps.AddUnique(C);
#if ADO_WITH_GEOMETRY_COLLECTION
			if (UGeometryCollectionComponent* GCComp = Cast<UGeometryCollectionComponent>(C))
			{
				bHasGeometryCollection = true;
				if (ULevel* Lvl = GCComp->GetComponentLevel())
				{
					GcLevels.Add(Lvl);
				}
				TArray<USceneComponent*> AttachedChildren;
				GCComp->GetChildrenComponents(true, AttachedChildren);
				for (USceneComponent* Child : AttachedChildren)
				{
					if (UPrimitiveComponent* ChildPrim = Cast<UPrimitiveComponent>(Child))
					{
						if (ChildPrim->IsVisible())
						{
							OutExpandedComps.AddUnique(ChildPrim);
						}
					}
				}
				// UE 5.9 ISMPoolComponent.cpp:133-143 attaches Editor ISMPool ISMComponents to OwningActor->GetRootComponent()
				// (not GCComp), while their Outer chain belongs to GCComp / GCComp->GetCustomRenderer().
				UObject* CustomRendererObj = Cast<UObject>(GCComp->GetCustomRenderer());
				if (AActor* Owner = GCComp->GetOwner())
				{
					TInlineComponentArray<UInstancedStaticMeshComponent*> OwnerIsms(Owner);
					for (UInstancedStaticMeshComponent* Ism : OwnerIsms)
					{
						if (Ism && Ism->IsVisible() && (Ism->IsIn(GCComp) || (CustomRendererObj && Ism->IsIn(CustomRendererObj))))
						{
							OutExpandedComps.AddUnique(Ism);
						}
					}
				}
			}
#endif
		}
#if ADO_WITH_GEOMETRY_COLLECTION
		if (bHasGeometryCollection && World)
		{
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				AActor* Act = *It;
				if (!Act) continue;
				const FString ClsName = Act->GetClass()->GetName();
				const bool bIsIsmPool = ClsName.Contains(TEXT("ISMPool")) && (GcLevels.IsEmpty() || GcLevels.Contains(Act->GetLevel()));
				const bool bIsTransientGc = bIncludeTransientGcActors && ClsName.Contains(TEXT("GeometryCollection"));
				if (bIsIsmPool || bIsTransientGc)
				{
					TInlineComponentArray<UPrimitiveComponent*> PoolPrims(Act);
					for (UPrimitiveComponent* Prim : PoolPrims)
					{
						if (Prim && Prim->IsVisible())
						{
							OutExpandedComps.AddUnique(Prim);
						}
					}
				}
			}
		}
#endif
	}

	namespace ScopedCVarInternal
	{
		static FCriticalSection GScopeTagPoolMutex;
		static TArray<int32> GFreeScopeTagSlots;
		static int32 GAllocatedScopeTagSlots = 0;

		static int32 AcquireScopeTagSlot(FName& OutTag)
		{
			FScopeLock Lock(&GScopeTagPoolMutex);
			int32 Slot = INDEX_NONE;
			if (GFreeScopeTagSlots.Num() > 0)
			{
				Slot = GFreeScopeTagSlots.Pop(EAllowShrinking::No);
			}
			else
			{
				Slot = GAllocatedScopeTagSlots++;
			}
#define ADO_STRINGIZE_ANSI_INNER(X) #X
#define ADO_STRINGIZE_ANSI(X) ADO_STRINGIZE_ANSI_INNER(X)
			OutTag = FName(*FString::Printf(TEXT("ADO_ScopedCVar_%s_%d"), ANSI_TO_TCHAR(ADO_STRINGIZE_ANSI(ADO_NS)), Slot));
#undef ADO_STRINGIZE_ANSI
#undef ADO_STRINGIZE_ANSI_INNER
			return Slot;
		}

		static void ReleaseScopeTagSlot(int32 Slot)
		{
			if (Slot == INDEX_NONE) return;
			FScopeLock Lock(&GScopeTagPoolMutex);
			GFreeScopeTagSlots.Add(Slot);
		}
	}

	bool TryGetValidBoneWorldTransform(
		const USkinnedMeshComponent* SkinnedComp,
		int32 BoneIndex,
		FTransform& OutWorldTransform,
		bool bAllowRefPoseFallback)
	{
		if (!SkinnedComp || BoneIndex == INDEX_NONE) return false;
		const USkinnedAsset* SkinnedAsset = SkinnedComp->GetSkinnedAsset();
		const FReferenceSkeleton* RefSkel = SkinnedAsset ? &SkinnedAsset->GetRefSkeleton() : nullptr;
		if (RefSkel && (BoneIndex < 0 || BoneIndex >= RefSkel->GetNum())) return false;

		const FTransform CompToWorld = SkinnedComp->GetComponentTransform();
		if (CompToWorld.ContainsNaN()) return false;

		auto EvalRefPoseBoneCS = [&](const FReferenceSkeleton& InRef, int32 InIdx, FTransform& OutCS) -> bool
		{
			const TArray<FTransform>& RefPose = InRef.GetRefBonePose();
			if (!RefPose.IsValidIndex(InIdx)) return false;
			FTransform Acc = FTransform::Identity;
			int32 Cur = InIdx;
			int32 Guard = 0;
			while (Cur != INDEX_NONE && RefPose.IsValidIndex(Cur) && Guard++ < 512)
			{
				if (RefPose[Cur].ContainsNaN()) return false;
				Acc = Acc * RefPose[Cur];
				const int32 Parent = InRef.GetParentIndex(Cur);
				if (Parent == Cur) break;
				Cur = Parent;
			}
			if (Acc.ContainsNaN()) return false;
			OutCS = Acc;
			return true;
		};

		const USkinnedMeshComponent* Leader = SkinnedComp->LeaderPoseComponent.Get();
		if (Leader)
		{
			const USkeletalMeshComponent* LeaderSkel = Cast<USkeletalMeshComponent>(Leader);
			auto IsLeaderBoneEvaluated = [LeaderSkel](int32 InLeaderBoneIdx) -> bool
			{
				return !LeaderSkel || LeaderSkel->RequiredBones.IsEmpty() ||
					LeaderSkel->RequiredBones.Contains(static_cast<FBoneIndexType>(InLeaderBoneIdx));
			};
			const int32 NumLeaderTransforms = Leader->GetNumComponentSpaceTransforms();
			const TArray<int32>& LeaderBoneMap = SkinnedComp->GetLeaderBoneMap();
			if (NumLeaderTransforms > 0 && LeaderBoneMap.IsValidIndex(BoneIndex))
			{
				const int32 LeaderBoneIdx = LeaderBoneMap[BoneIndex];
				if (LeaderBoneIdx >= 0 && LeaderBoneIdx < NumLeaderTransforms && IsLeaderBoneEvaluated(LeaderBoneIdx))
				{
					const FTransform& LeaderCS = Leader->GetComponentSpaceTransforms()[LeaderBoneIdx];
					if (!LeaderCS.ContainsNaN())
					{
						const FTransform WorldXf = LeaderCS * CompToWorld;
						if (!WorldXf.ContainsNaN())
						{
							OutWorldTransform = WorldXf;
							return true;
						}
					}
				}
				else if (RefSkel)
				{
					// Bone missing or LOD-culled on leader: walk up follower hierarchy to nearest evaluated ancestor on leader
					const TArray<FTransform>& RefPose = RefSkel->GetRefBonePose();
					FTransform RelToAncestor = FTransform::Identity;
					int32 Cur = BoneIndex;
					int32 Guard = 0;
					while (Cur != INDEX_NONE && RefPose.IsValidIndex(Cur) && Guard++ < 512)
					{
						if (LeaderBoneMap.IsValidIndex(Cur))
						{
							const int32 AncLeaderIdx = LeaderBoneMap[Cur];
							if (AncLeaderIdx >= 0 && AncLeaderIdx < NumLeaderTransforms && IsLeaderBoneEvaluated(AncLeaderIdx))
							{
								const FTransform& AncCS = Leader->GetComponentSpaceTransforms()[AncLeaderIdx];
								if (!AncCS.ContainsNaN())
								{
									const FTransform WorldXf = (RelToAncestor * AncCS) * CompToWorld;
									if (!WorldXf.ContainsNaN())
									{
										OutWorldTransform = WorldXf;
										return true;
									}
								}
								break;
							}
						}
						if (RefPose[Cur].ContainsNaN()) break;
						RelToAncestor = RelToAncestor * RefPose[Cur];
						const int32 Parent = RefSkel->GetParentIndex(Cur);
						if (Parent == Cur) break;
						Cur = Parent;
					}
				}
			}
			if (bAllowRefPoseFallback && RefSkel && (NumLeaderTransforms == 0 || LeaderBoneMap.IsEmpty()))
			{
				FTransform RefCS;
				if (EvalRefPoseBoneCS(*RefSkel, BoneIndex, RefCS))
				{
					const FTransform WorldXf = RefCS * CompToWorld;
					if (!WorldXf.ContainsNaN())
					{
						OutWorldTransform = WorldXf;
						return true;
					}
				}
			}
			return false;
		}

		const int32 NumTransforms = SkinnedComp->GetNumComponentSpaceTransforms();
		if (BoneIndex >= 0 && BoneIndex < NumTransforms)
		{
			const USkeletalMeshComponent* SkelComp = Cast<USkeletalMeshComponent>(SkinnedComp);
			if (SkelComp && SkelComp->RequiredBones.Num() > 0 &&
				!SkelComp->RequiredBones.Contains(static_cast<FBoneIndexType>(BoneIndex)))
			{
				// Unevaluated LOD bone is left at Identity by UE 5.9; reject as invalid live transform
				return false;
			}
			const FTransform& BoneCS = SkinnedComp->GetComponentSpaceTransforms()[BoneIndex];
			if (!BoneCS.ContainsNaN())
			{
				const FTransform WorldXf = BoneCS * CompToWorld;
				if (!WorldXf.ContainsNaN())
				{
					OutWorldTransform = WorldXf;
					return true;
				}
			}
			return false;
		}

		if (bAllowRefPoseFallback && RefSkel && NumTransforms == 0)
		{
			FTransform RefCS;
			if (EvalRefPoseBoneCS(*RefSkel, BoneIndex, RefCS))
			{
				const FTransform WorldXf = RefCS * CompToWorld;
				if (!WorldXf.ContainsNaN())
				{
					OutWorldTransform = WorldXf;
					return true;
				}
			}
		}
		return false;
	}

	bool TryGetValidBoneWorldLocation(
		const USkinnedMeshComponent* SkinnedComp,
		FName BoneName,
		FVector& OutWorldLocation,
		bool bAllowRefPoseFallback)
	{
		if (!SkinnedComp || BoneName.IsNone()) return false;
		const int32 BoneIdx = SkinnedComp->GetBoneIndex(BoneName);
		if (BoneIdx == INDEX_NONE) return false;
		FTransform WorldXf;
		if (!TryGetValidBoneWorldTransform(SkinnedComp, BoneIdx, WorldXf, bAllowRefPoseFallback))
		{
			return false;
		}
		const FVector Loc = WorldXf.GetLocation();
		if (Loc.ContainsNaN()) return false;
		OutWorldLocation = Loc;
		return true;
	}

	FString FindNearestBoneName(const USkinnedMeshComponent* SkinnedComp, const FVector& WorldPos)
	{
		FString Best;
		if (!IsValid(SkinnedComp) || WorldPos.ContainsNaN()) return Best;
		double BestDistSq = DBL_MAX;
		for (int32 b = 0; b < SkinnedComp->GetNumBones(); ++b)
		{
			FTransform WorldXf;
			if (!TryGetValidBoneWorldTransform(SkinnedComp, b, WorldXf)) continue;
			const double DistSq = FVector::DistSquared(WorldXf.GetLocation(), WorldPos);
			if (DistSq < BestDistSq)
			{
				BestDistSq = DistSq;
				Best = SkinnedComp->GetBoneName(b).ToString();
			}
		}
		return Best;
	}

	void ResolveHumanoidSkeletonLandmarks(
		const USkinnedMeshComponent* SkinnedComp,
		FHumanoidSkeletonLandmarks& OutLandmarks,
		bool bAllowRefPoseFallback)
	{
		OutLandmarks = FHumanoidSkeletonLandmarks();
		if (!SkinnedComp) return;

		auto TryAnyBoneLoc = [&](std::initializer_list<const TCHAR*> Candidates, FVector& OutLoc, int32* OutIdx = nullptr) -> bool
		{
			for (const TCHAR* Name : Candidates)
			{
				const int32 Idx = SkinnedComp->GetBoneIndex(FName(Name));
				if (Idx == INDEX_NONE) continue;
				FTransform Xf;
				if (TryGetValidBoneWorldTransform(SkinnedComp, Idx, Xf, bAllowRefPoseFallback))
				{
					const FVector Loc = Xf.GetLocation();
					if (!Loc.ContainsNaN())
					{
						OutLoc = Loc;
						if (OutIdx) *OutIdx = Idx;
						return true;
					}
				}
			}
			return false;
		};

		auto TryAnyBoneXf = [&](std::initializer_list<const TCHAR*> Candidates, FTransform& OutXf, int32& OutIdx) -> bool
		{
			for (const TCHAR* Name : Candidates)
			{
				const int32 Idx = SkinnedComp->GetBoneIndex(FName(Name));
				if (Idx == INDEX_NONE) continue;
				FTransform Xf;
				if (TryGetValidBoneWorldTransform(SkinnedComp, Idx, Xf, bAllowRefPoseFallback) && !Xf.GetLocation().ContainsNaN())
				{
					OutXf = Xf;
					OutIdx = Idx;
					return true;
				}
			}
			return false;
		};

		auto TryAnyPair = [&](std::initializer_list<TPair<const TCHAR*, const TCHAR*>> Pairs,
			FVector& OutL, FVector& OutR, int32* OutLIdx = nullptr, int32* OutRIdx = nullptr) -> bool
		{
			for (const auto& P : Pairs)
			{
				const int32 LIdx = SkinnedComp->GetBoneIndex(FName(P.Key));
				const int32 RIdx = SkinnedComp->GetBoneIndex(FName(P.Value));
				if (LIdx == INDEX_NONE || RIdx == INDEX_NONE) continue;
				FTransform LXf, RXf;
				if (TryGetValidBoneWorldTransform(SkinnedComp, LIdx, LXf, bAllowRefPoseFallback) &&
					TryGetValidBoneWorldTransform(SkinnedComp, RIdx, RXf, bAllowRefPoseFallback) &&
					!LXf.GetLocation().ContainsNaN() && !RXf.GetLocation().ContainsNaN())
				{
					OutL = LXf.GetLocation();
					OutR = RXf.GetLocation();
					if (OutLIdx) *OutLIdx = LIdx;
					if (OutRIdx) *OutRIdx = RIdx;
					return true;
				}
			}
			return false;
		};

		OutLandmarks.bHasPelvis = TryAnyBoneLoc(
			{ TEXT("pelvis"), TEXT("hips"), TEXT("mixamorig:Hips"), TEXT("Hips"), TEXT("Pelvis"), TEXT("Bip01_Pelvis"), TEXT("hip") },
			OutLandmarks.PelvisLoc);

		OutLandmarks.bHasNeck = TryAnyBoneLoc(
			{ TEXT("neck_01"), TEXT("neck"), TEXT("mixamorig:Neck"), TEXT("Neck"), TEXT("neck_02"), TEXT("Bip01_Neck") },
			OutLandmarks.NeckLoc);

		OutLandmarks.bHasSpineTop = TryAnyBoneLoc(
			{ TEXT("spine_05"), TEXT("spine_04"), TEXT("spine_03"), TEXT("mixamorig:Spine2"), TEXT("UpperChest"), TEXT("Chest"), TEXT("spine.003"), TEXT("spine.002"), TEXT("Bip01_Spine2") },
			OutLandmarks.SpineTopLoc);

		OutLandmarks.bHasSpineMid = TryAnyBoneLoc(
			{ TEXT("spine_03"), TEXT("spine_02"), TEXT("mixamorig:Spine1"), TEXT("mixamorig:Spine"), TEXT("spine.002"), TEXT("spine.001"), TEXT("Bip01_Spine1"), TEXT("Spine"), TEXT("Chest") },
			OutLandmarks.SpineMidLoc);

		OutLandmarks.bHasHead = TryAnyBoneXf(
			{ TEXT("head"), TEXT("mixamorig:Head"), TEXT("Head"), TEXT("Bip01_Head") },
			OutLandmarks.HeadWorldTransform, OutLandmarks.HeadBoneIndex);

		OutLandmarks.bHasClavicles = TryAnyPair(
			{
				{ TEXT("clavicle_l"), TEXT("clavicle_r") },
				{ TEXT("mixamorig:LeftShoulder"), TEXT("mixamorig:RightShoulder") },
				{ TEXT("LeftShoulder"), TEXT("RightShoulder") },
				{ TEXT("shoulder_l"), TEXT("shoulder_r") },
				{ TEXT("shoulder.L"), TEXT("shoulder.R") },
				{ TEXT("clavicle.L"), TEXT("clavicle.R") },
				{ TEXT("L_Clavicle"), TEXT("R_Clavicle") },
				{ TEXT("Bip01_L_Clavicle"), TEXT("Bip01_R_Clavicle") }
			},
			OutLandmarks.ClavicleLLoc, OutLandmarks.ClavicleRLoc,
			&OutLandmarks.ClavicleLBoneIndex, &OutLandmarks.ClavicleRBoneIndex);

		OutLandmarks.bHasUpperArms = TryAnyPair(
			{
				{ TEXT("upperarm_l"), TEXT("upperarm_r") },
				{ TEXT("mixamorig:LeftArm"), TEXT("mixamorig:RightArm") },
				{ TEXT("LeftUpperArm"), TEXT("RightUpperArm") },
				{ TEXT("LeftArm"), TEXT("RightArm") },
				{ TEXT("upper_arm.L"), TEXT("upper_arm.R") },
				{ TEXT("upperarm.L"), TEXT("upperarm.R") },
				{ TEXT("arm_l"), TEXT("arm_r") },
				{ TEXT("L_UpperArm"), TEXT("R_UpperArm") },
				{ TEXT("Bip01_L_UpperArm"), TEXT("Bip01_R_UpperArm") }
			},
			OutLandmarks.UpperArmLLoc, OutLandmarks.UpperArmRLoc,
			&OutLandmarks.UpperArmLBoneIndex, &OutLandmarks.UpperArmRBoneIndex);

		OutLandmarks.bHasThighs = TryAnyPair(
			{
				{ TEXT("thigh_l"), TEXT("thigh_r") },
				{ TEXT("mixamorig:LeftUpLeg"), TEXT("mixamorig:RightUpLeg") },
				{ TEXT("LeftUpperLeg"), TEXT("RightUpperLeg") },
				{ TEXT("LeftUpLeg"), TEXT("RightUpLeg") },
				{ TEXT("thigh.L"), TEXT("thigh.R") },
				{ TEXT("Bip01_L_Thigh"), TEXT("Bip01_R_Thigh") }
			},
			OutLandmarks.ThighLLoc, OutLandmarks.ThighRLoc) &&
			TryAnyPair(
			{
				{ TEXT("calf_l"), TEXT("calf_r") },
				{ TEXT("mixamorig:LeftLeg"), TEXT("mixamorig:RightLeg") },
				{ TEXT("LeftLowerLeg"), TEXT("RightLowerLeg") },
				{ TEXT("LeftLeg"), TEXT("RightLeg") },
				{ TEXT("shin.L"), TEXT("shin.R") },
				{ TEXT("Bip01_L_Calf"), TEXT("Bip01_R_Calf") }
			},
			OutLandmarks.KneeLLoc, OutLandmarks.KneeRLoc);

		OutLandmarks.bHasEyes = TryAnyPair(
			{
				{ TEXT("FACIAL_L_Eye"), TEXT("FACIAL_R_Eye") },
				{ TEXT("eye_l"), TEXT("eye_r") },
				{ TEXT("eyeball_l"), TEXT("eyeball_r") },
				{ TEXT("mixamorig:LeftEye"), TEXT("mixamorig:RightEye") },
				{ TEXT("LeftEye"), TEXT("RightEye") },
				{ TEXT("eye.L"), TEXT("eye.R") }
			},
			OutLandmarks.EyeLLoc, OutLandmarks.EyeRLoc);
	}

	FScopedIntCVarOverrides::FScopedIntCVarOverrides(bool bInFlushBeforeAndAfter)
		: bFlushBeforeAndAfter(bInFlushBeforeAndAfter)
	{
	}

	FScopedIntCVarOverrides::~FScopedIntCVarOverrides()
	{
		RestoreAll();
	}

	void FScopedIntCVarOverrides::OverrideInt(const TCHAR* Name, int32 TempVal)
	{
		if (!Name) return;
		IConsoleVariable* V = IConsoleManager::Get().FindConsoleVariable(Name);
		if (!V) return;

		if (bFlushBeforeAndAfter && !bFlushedBeforeOverride)
		{
			FlushRenderingCommands();
			bFlushedBeforeOverride = true;
		}

		const int32 PrevVal = V->GetInt();
		const EConsoleVariableFlags PrevSetBy = static_cast<EConsoleVariableFlags>(V->GetFlags() & ECVF_SetByMask);
		const bool bWasConsole = (PrevSetBy >= ECVF_SetByConsole);
		Saved.Add({ V, PrevVal, 0.0f, false, bWasConsole });
		if (bWasConsole)
		{
			V->Set(TempVal, ECVF_SetByConsole);
		}
		else
		{
			if (ScopeTagSlot == INDEX_NONE)
			{
				ScopeTagSlot = ScopedCVarInternal::AcquireScopeTagSlot(ScopeTag);
			}
			bUsedScopeTag = true;
			V->Set(TempVal, ECVF_SetByTemp, ScopeTag);
		}
	}

	void FScopedIntCVarOverrides::OverrideIntIf(const TCHAR* Name, int32 ExpectedCurrentVal, int32 TempVal)
	{
		if (!Name) return;
		if (IConsoleVariable* V = IConsoleManager::Get().FindConsoleVariable(Name))
		{
			if (V->GetInt() == ExpectedCurrentVal)
			{
				OverrideInt(Name, TempVal);
			}
		}
	}

	void FScopedIntCVarOverrides::OverrideIntIfLess(const TCHAR* Name, int32 MinRequiredVal)
	{
		if (!Name) return;
		if (IConsoleVariable* V = IConsoleManager::Get().FindConsoleVariable(Name))
		{
			if (V->GetInt() < MinRequiredVal)
			{
				OverrideInt(Name, MinRequiredVal);
			}
		}
	}

	void FScopedIntCVarOverrides::OverrideIntIfNotEqual(const TCHAR* Name, int32 TempVal)
	{
		if (!Name) return;
		if (IConsoleVariable* V = IConsoleManager::Get().FindConsoleVariable(Name))
		{
			if (V->GetInt() != TempVal)
			{
				OverrideInt(Name, TempVal);
			}
		}
	}

	void FScopedIntCVarOverrides::OverrideFloat(const TCHAR* Name, float TempVal)
	{
		if (!Name) return;
		IConsoleVariable* V = IConsoleManager::Get().FindConsoleVariable(Name);
		if (!V) return;

		if (bFlushBeforeAndAfter && !bFlushedBeforeOverride)
		{
			FlushRenderingCommands();
			bFlushedBeforeOverride = true;
		}

		const float PrevVal = V->GetFloat();
		const EConsoleVariableFlags PrevSetBy = static_cast<EConsoleVariableFlags>(V->GetFlags() & ECVF_SetByMask);
		const bool bWasConsole = (PrevSetBy >= ECVF_SetByConsole);
		Saved.Add({ V, 0, PrevVal, true, bWasConsole });
		if (bWasConsole)
		{
			V->Set(TempVal, ECVF_SetByConsole);
		}
		else
		{
			if (ScopeTagSlot == INDEX_NONE)
			{
				ScopeTagSlot = ScopedCVarInternal::AcquireScopeTagSlot(ScopeTag);
			}
			bUsedScopeTag = true;
			V->Set(TempVal, ECVF_SetByTemp, ScopeTag);
		}
	}

	void FScopedIntCVarOverrides::OverrideFloatIfNotEqual(const TCHAR* Name, float TempVal)
	{
		if (!Name) return;
		if (IConsoleVariable* V = IConsoleManager::Get().FindConsoleVariable(Name))
		{
			if (!FMath::IsNearlyEqual(V->GetFloat(), TempVal, 1.0e-4f))
			{
				OverrideFloat(Name, TempVal);
			}
		}
	}

	void FScopedIntCVarOverrides::RestoreAll()
	{
		if (Saved.IsEmpty()) return;
		if (bFlushBeforeAndAfter)
		{
			FlushRenderingCommands();
			PipelineStateCache::WaitForAllTasks();
		}
		for (int32 i = Saved.Num() - 1; i >= 0; --i)
		{
			const FSavedEntry& S = Saved[i];
			if (!S.Var) continue;
			if (S.bWasConsolePriority)
			{
				if (S.bIsFloat)
				{
					S.Var->Set(S.PrevFloatVal, ECVF_SetByConsole);
				}
				else
				{
					S.Var->Set(S.PrevVal, ECVF_SetByConsole);
				}
			}
			else
			{
				// UE 5.9 IConsoleVariable::Unset restores the previous priority value and fires OnChanged once
				// (ConsoleManager.cpp:1226-1241); avoid calling Set() first, which would double-fire change delegates.
				S.Var->Unset(ECVF_SetByTemp, ScopeTag);
			}
		}
		if (bUsedScopeTag && !ScopeTag.IsNone())
		{
			// UE 5.9 ConsoleManager.cpp:1141, 3593-3608: Var->Unset() leaves TaggedCVars[ScopeTag] heap-allocated;
			// UnsetAllConsoleVariablesWithTag frees and removes the bucket (fast no-op for already-unset vars).
			IConsoleManager::Get().UnsetAllConsoleVariablesWithTag(ScopeTag, ECVF_SetByTemp);
			bUsedScopeTag = false;
		}
		if (ScopeTagSlot != INDEX_NONE)
		{
			ScopedCVarInternal::ReleaseScopeTagSlot(ScopeTagSlot);
			ScopeTagSlot = INDEX_NONE;
			ScopeTag = NAME_None;
		}
		Saved.Reset();
		bFlushedBeforeOverride = false;
	}

	FCaptureSession::FCaptureSession(UWorld* InWorld, int32 InResolution, bool bInEnableHardwareRhi)
		: World(InWorld)
		, Resolution(FMath::Clamp(InResolution, 128, 1024))
		, bHardwareRhi(bInEnableHardwareRhi && !GUsingNullRHI && GDynamicRHI != nullptr && FApp::CanEverRender() && InWorld != nullptr && InWorld->Scene != nullptr)
		, ScopedCVars(/*bInFlushBeforeAndAfter=*/true)
	{
		if (bHardwareRhi)
		{
			ScopedCVars.OverrideInt(TEXT("r.AsyncPipelineCompile"), 0);
			ScopedCVars.OverrideInt(TEXT("r.RayTracing.NonBlockingPipelineCreation"), 0);
			ScopedCVars.OverrideInt(TEXT("r.PSOPrecaching"), 0);
			ScopedCVars.OverrideIntIf(TEXT("r.SkinCache.Mode"), 0, 1);
			// Ensure SCS_SceneDepth runs the full deferred path instead of DepthPrepassOnly (which skips HairStrands).
			ScopedCVars.OverrideInt(TEXT("r.SceneCapture.DepthPrepassOptimization"), 0);

			FloatRT.Reset(NewObject<UTextureRenderTarget2D>(GetTransientPackage(), NAME_None, RF_Transient));
			FloatRT->RenderTargetFormat = ETextureRenderTargetFormat::RTF_RGBA32f;
			FloatRT->ClearColor = FLinearColor(0.0f, 0.0f, 0.0f, 0.0f);
			FloatRT->bAutoGenerateMips = false;
			FloatRT->InitAutoFormat(Resolution, Resolution);
			FloatRT->UpdateResourceImmediate(true);

			CaptureComp.Reset(NewObject<USceneCaptureComponent2D>(World, NAME_None, RF_Transient));
			CaptureComp->ProjectionType = ECameraProjectionMode::Perspective;
			CaptureComp->bAutoCalculateOrthoPlanes = false;
			CaptureComp->FOVAngle = 28.0f;
			CaptureComp->PrimitiveRenderMode = ESceneCapturePrimitiveRenderMode::PRM_UseShowOnlyList;
			CaptureComp->bCaptureEveryFrame = false;
			CaptureComp->bCaptureOnMovement = false;
			CaptureComp->bAlwaysPersistRenderingState = true;
			CaptureComp->LODDistanceFactor = 0.15f;
			CaptureComp->TextureTarget = FloatRT.Get();
			CaptureComp->ShowFlags.SetTemporalAA(false);
			CaptureComp->ShowFlags.SetAntiAliasing(false);
			CaptureComp->ShowFlags.SetMotionBlur(false);
			CaptureComp->bUseRayTracingIfEnabled = false;
			CaptureComp->bOverrideVirtualTextureThrottle = true;
			CaptureComp->RegisterComponentWithWorld(World);
		}
	}

	FCaptureSession::~FCaptureSession()
	{
		for (const FSavedSkinCacheUsage& SavedUsage : SavedSkinCacheUsages)
		{
			if (USkinnedMeshComponent* Skinned = SavedUsage.Comp.Get())
			{
				Skinned->SkinCacheUsage = SavedUsage.PrevUsage;
				if (Skinned->IsRegistered()) Skinned->RecreateRenderState_Concurrent();
				else Skinned->MarkRenderStateDirty();
			}
		}
		SavedSkinCacheUsages.Reset();

		if (CaptureComp.IsValid())
		{
			CaptureComp->TextureTarget = nullptr;
			CaptureComp->DestroyComponent();
			CaptureComp.Reset();
		}
		if (FloatRT.IsValid())
		{
			FloatRT->ReleaseResource();
			FlushRenderingCommands();
			FloatRT.Reset();
		}
		if (bHardwareRhi)
		{
			ScopedCVars.RestoreAll();
		}
	}

	bool FCaptureSession::HasHardwareRhi() const
	{
		return bHardwareRhi && CaptureComp.IsValid() && FloatRT.IsValid();
	}

	void FCaptureSession::ConfigureLookdevLightingFromProjectSettings()
	{
		if (!HasHardwareRhi()) return;

		auto GetCVarInt = [](const TCHAR* Name, int32 DefaultVal) -> int32
		{
			const IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name);
			return Var ? Var->GetInt() : DefaultVal;
		};

		const int32 GiMethodInt = GetCVarInt(TEXT("r.DynamicGlobalIlluminationMethod"), static_cast<int32>(EDynamicGlobalIlluminationMethod::Lumen));
		const int32 ReflMethodInt = GetCVarInt(TEXT("r.ReflectionMethod"), static_cast<int32>(EReflectionMethod::Lumen));
		const bool bRtProject = GetCVarInt(TEXT("r.RayTracing"), 0) != 0;
		const bool bRtRuntime = bRtProject && (GetCVarInt(TEXT("r.RayTracing.Enable"), 1) != 0);

		EDynamicGlobalIlluminationMethod::Type GiMethod = EDynamicGlobalIlluminationMethod::None;
		switch (GiMethodInt)
		{
		case static_cast<int32>(EDynamicGlobalIlluminationMethod::Lumen):       GiMethod = EDynamicGlobalIlluminationMethod::Lumen; break;
		case static_cast<int32>(EDynamicGlobalIlluminationMethod::ScreenSpace): GiMethod = EDynamicGlobalIlluminationMethod::ScreenSpace; break;
		case static_cast<int32>(EDynamicGlobalIlluminationMethod::Plugin):      GiMethod = EDynamicGlobalIlluminationMethod::Plugin; break;
		default:                                                                 GiMethod = EDynamicGlobalIlluminationMethod::None; break;
		}

		EReflectionMethod::Type ReflMethod = EReflectionMethod::None;
		switch (ReflMethodInt)
		{
		case static_cast<int32>(EReflectionMethod::Lumen):       ReflMethod = EReflectionMethod::Lumen; break;
		case static_cast<int32>(EReflectionMethod::ScreenSpace): ReflMethod = EReflectionMethod::ScreenSpace; break;
		default:                                                  ReflMethod = EReflectionMethod::None; break;
		}

		CaptureComp->PostProcessSettings.bOverride_DynamicGlobalIlluminationMethod = true;
		CaptureComp->PostProcessSettings.DynamicGlobalIlluminationMethod = GiMethod;
		CaptureComp->PostProcessSettings.bOverride_ReflectionMethod = true;
		CaptureComp->PostProcessSettings.ReflectionMethod = ReflMethod;
		if (GiMethod == EDynamicGlobalIlluminationMethod::Lumen || ReflMethod == EReflectionMethod::Lumen)
		{
			CaptureComp->PostProcessSettings.bOverride_LumenSurfaceCacheResolution = true;
			CaptureComp->PostProcessSettings.LumenSurfaceCacheResolution = 1.0f;
		}
		// UE 5.9 SceneCaptureRendering.cpp:781: bUseRayTracingIfEnabled gates ALL SceneCapture ray tracing
		// (RT Shadows, MegaLights RT, RT Translucency, standalone RT reflections), not only Lumen HWRT.
		CaptureComp->bUseRayTracingIfEnabled = bRtRuntime;
	}

	void FCaptureSession::PrepareFrameForComponents(const TArray<UPrimitiveComponent*>& Components)
	{
		CachedGeometry.Reset();
		PendingGpuSkinDispatchComps.Reset();
		DispatchedSinceInvalidateAll.Reset();
		bAllPendingGpuSkinDispatch = false;
		if (!bHardwareRhi || !World) return;

		if (!World->IsGameWorld() || World->IsPaused())
		{
			++GFrameCounter;
			if (World->Scene)
			{
				World->Scene->IncrementFrameNumber();
			}
		}

#if WITH_EDITOR
		TSet<UMaterialInterface*> UniqueMaterials;
#endif
		for (UPrimitiveComponent* Prim : Components)
		{
			if (!Prim) continue;
			if (USkinnedMeshComponent* Skinned = Cast<USkinnedMeshComponent>(Prim))
			{
				EnsureComponentSkinCacheReady(Skinned);
				// UE 5.9 SendAllEndOfFrameUpdates() only enqueues into FScene::SkeletalMeshUpdater;
				// FGPUSkinCache::Dispatch() executes strictly inside FScene::Update() (CaptureScene()).
				// Mark every prepared skinned component as needing a fresh GPU dispatch before VRAM readback!
				PendingGpuSkinDispatchComps.Add(Skinned);
			}
#if WITH_EDITOR
			const int32 NumMats = Prim->GetNumMaterials();
			for (int32 MatIdx = 0; MatIdx < NumMats; ++MatIdx)
			{
				if (UMaterialInterface* MatIf = Prim->GetMaterial(MatIdx))
				{
					UniqueMaterials.Add(MatIf);
				}
			}
#endif
		}
#if WITH_EDITOR
		// Synchronously submit and finish any pending on-demand shaders BEFORE SendAllEndOfFrameUpdates()
		// so freshly loaded materials never render WorldGridMaterial fallback on View 0 (MaterialInterface.cpp:2622).
		for (UMaterialInterface* MatIf : UniqueMaterials)
		{
			MatIf->EnsureIsComplete();
		}
#endif
		FAssetCompilingManager::Get().FinishAllCompilation();
		PipelineStateCache::WaitForAllTasks();
		World->SendAllEndOfFrameUpdates();
		FlushRenderingCommands();
	}

	void FCaptureSession::InvalidateComponentCache(UPrimitiveComponent* Comp)
	{
		if (Comp)
		{
			CachedGeometry.Remove(Comp);
			if (USkinnedMeshComponent* Skinned = Cast<USkinnedMeshComponent>(Comp))
			{
				Skinned->ClearMotionVector();
				Skinned->MarkRenderDynamicDataDirty();
				PendingGpuSkinDispatchComps.Add(Skinned);
				DispatchedSinceInvalidateAll.Remove(Skinned);
			}
		}
		else
		{
			for (const auto& KV : CachedGeometry)
			{
				if (USkinnedMeshComponent* Skinned = Cast<USkinnedMeshComponent>(KV.Key.Get()))
				{
					Skinned->ClearMotionVector();
					Skinned->MarkRenderDynamicDataDirty();
				}
			}
			CachedGeometry.Reset();
			PendingGpuSkinDispatchComps.Reset();
			DispatchedSinceInvalidateAll.Reset();
			bAllPendingGpuSkinDispatch = true;
		}
	}

	const FActualGpuMeshReadbackData* FCaptureSession::GetOrReadGeometry(UPrimitiveComponent* Comp)
	{
		if (!Comp) return nullptr;
		if (const TUniquePtr<FActualGpuMeshReadbackData>* Existing = CachedGeometry.Find(Comp))
		{
			return Existing->Get();
		}

		TUniquePtr<FActualGpuMeshReadbackData> Data = MakeUnique<FActualGpuMeshReadbackData>();
		bool bOk = false;
		if (USkinnedMeshComponent* Skinned = Cast<USkinnedMeshComponent>(Comp))
		{
			if (bHardwareRhi)
			{
				auto DispatchSkinCacheCapture = [&]()
				{
					if (!CaptureComp.IsValid() || !World) return;
					const FBox CompBox = Skinned->Bounds.GetBox();
					const FVector Center = CompBox.IsValid ? CompBox.GetCenter() : Skinned->GetComponentLocation();
					const float Span = CompBox.IsValid ? FMath::Max(static_cast<float>(CompBox.GetSize().GetMax()), 25.0f) : 120.0f;
					const float FrameCamDist = Span * 2.5f;
					const FVector FrameCamLoc = Center + FVector(0.0, FrameCamDist, 0.0);
					const FRotator FrameCamRot = (Center - FrameCamLoc).Rotation();
					const float FrameOrthoW = FMath::Max(Span * 1.4f, 40.0f);

					TArray<UPrimitiveComponent*> SingleComp = { Skinned };
					const float DispatchFar = FMath::Max(FrameCamDist + Span * 2.5f, 400.0f);
					const float EffectiveDispatchFar = (DispatchFar < 100000.0f) ? DispatchFar : -1.0f;
					MarkCameraCutIfViewChanged(SingleComp, FrameCamLoc, FrameCamRot, /*bOrthographic=*/true, FrameOrthoW, 0u, EffectiveDispatchFar);
					CaptureComp->ProjectionType = ECameraProjectionMode::Orthographic;
					CaptureComp->OrthoWidth = FrameOrthoW;
					CaptureComp->MaxViewDistanceOverride = EffectiveDispatchFar;
					CaptureComp->SetWorldLocationAndRotation(FrameCamLoc, FrameCamRot);
					CaptureComp->PrimitiveRenderMode = ESceneCapturePrimitiveRenderMode::PRM_UseShowOnlyList;
					CaptureComp->ClearShowOnlyComponents();
					CaptureComp->ShowOnlyComponent(Skinned);
					CaptureComp->CaptureSource = ESceneCaptureSource::SCS_SceneDepth;
					World->SendAllEndOfFrameUpdates();
					CaptureComp->CaptureScene();
					FlushRenderingCommands();
				};

				auto HasWarmSkinCacheEntry = [&]() -> bool
				{
					const FSkeletalMeshObject* CurMeshObj = Skinned->GetMeshObject();
					if (!CurMeshObj) return false;
					bool bWarm = false;
					ENQUEUE_RENDER_COMMAND(ADOProbeWarmSkinCache)(
						[CurMeshObj, &bWarm](FRHICommandListImmediate& RHICmdList)
						{
							FCachedGeometry TmpGeom;
							FRDGBuilder GraphBuilder(RHICmdList, RDG_EVENT_NAME("ADO_ProbeWarmSkinCache"));
							// UE 5.9 SkeletalRenderGPUSkin.cpp:2865-2874 adds default sections with null PositionBuffer
							// before allocation, so verify at least one section actually has an allocated PositionBuffer!
							if (CurMeshObj && CurMeshObj->GetCachedGeometry(GraphBuilder, TmpGeom))
							{
								for (const FCachedGeometry::Section& Sec : TmpGeom.Sections)
								{
									if (Sec.PositionBuffer != nullptr)
									{
										bWarm = true;
										break;
									}
								}
							}
							GraphBuilder.Execute();
						});
					FlushRenderingCommands();
					return bWarm;
				};

				const bool bNeedsFreshDispatch =
					PendingGpuSkinDispatchComps.Contains(Skinned) ||
					(bAllPendingGpuSkinDispatch && !DispatchedSinceInvalidateAll.Contains(Skinned));
				if (bNeedsFreshDispatch)
				{
					// Execute EnsureComponentSkinCacheReady BEFORE probing HasWarmSkinCacheEntry because flipping
					// SkinCacheUsage to Enabled calls RecreateRenderState_Concurrent() and destroys any old entry!
					// On a cold/newly-recreated component with zero allocated FGPUSkinCache buffer, prime allocation on
					// pass 1 and dispatch pass 2 cleanly so FSceneViewExtension post-cloth deformers see the entry.
					EnsureComponentSkinCacheReady(Skinned);
					const bool bHadWarmEntry = IsValid(Skinned) && HasWarmSkinCacheEntry();
					DispatchSkinCacheCapture();
					if (!bHadWarmEntry && IsValid(Skinned))
					{
						Skinned->MarkRenderDynamicDataDirty();
						DispatchSkinCacheCapture();
					}
					PendingGpuSkinDispatchComps.Remove(Skinned);
					DispatchedSinceInvalidateAll.Add(Skinned);
					bOk = ReadActualGpuSkinCacheGeometryForComponent(Skinned, *Data);
				}
				else
				{
					bOk = ReadActualGpuSkinCacheGeometryForComponent(Skinned, *Data);
					if (!bOk)
					{
						EnsureComponentSkinCacheReady(Skinned);
						DispatchSkinCacheCapture();
						if (IsValid(Skinned))
						{
							Skinned->MarkRenderDynamicDataDirty();
							DispatchSkinCacheCapture();
						}
						PendingGpuSkinDispatchComps.Remove(Skinned);
						DispatchedSinceInvalidateAll.Add(Skinned);
						bOk = ReadActualGpuSkinCacheGeometryForComponent(Skinned, *Data);
					}
				}
			}
			if (!bOk)
			{
				bOk = ExtractActualWorldGeometryForPrimitive(Skinned, *Data);
			}
		}
		else
		{
			bOk = ExtractActualWorldGeometryForPrimitive(Comp, *Data);
		}
		if (!bOk) return nullptr;
		FActualGpuMeshReadbackData* RawPtr = Data.Get();
		CachedGeometry.Add(Comp, MoveTemp(Data));
		return RawPtr;
	}

	bool FCaptureSession::CaptureAovFrame(
		const TArray<UPrimitiveComponent*>& ShowOnlyComps,
		const FVector& CamLoc,
		const FRotator& CamRot,
		bool bOrthographic,
		float OrthoWidthOrFov,
		bool bCaptureBaseColor,
		bool bCaptureHdrColor,
		FAovFrame& OutFrame,
		bool bEnableHairStrands,
		bool bDisableEnvironmentBackdrop)
	{
		OutFrame = FAovFrame();
		OutFrame.Width = Resolution;
		OutFrame.Height = Resolution;
		OutFrame.bOrthographic = bOrthographic;
		OutFrame.OrthoWidth = bOrthographic ? FMath::Max(OrthoWidthOrFov, 2.0f) : 100.0f;
		OutFrame.FovDeg = bOrthographic ? 28.0f : FMath::Clamp(OrthoWidthOrFov, 10.0f, 85.0f);
		OutFrame.CamLoc = CamLoc;
		OutFrame.CamRot = CamRot;

		if (!HasHardwareRhi())
		{
			return false;
		}

		TArray<UPrimitiveComponent*> ExpandedComps;
		ExpandShowOnlyComponentsForGeometryCollections(World, ShowOnlyComps, ExpandedComps);

		const bool PrevHair = CaptureComp->ShowFlags.Hair != 0;
		const bool PrevAtmosphere = CaptureComp->ShowFlags.Atmosphere != 0;
		const bool PrevFog = CaptureComp->ShowFlags.Fog != 0;
		const bool PrevVolumetricFog = CaptureComp->ShowFlags.VolumetricFog != 0;
		const bool PrevCloud = CaptureComp->ShowFlags.Cloud != 0;
		ON_SCOPE_EXIT
		{
			if (CaptureComp.IsValid())
			{
				CaptureComp->ShowFlags.SetHair(PrevHair);
				if (bDisableEnvironmentBackdrop)
				{
					CaptureComp->ShowFlags.SetAtmosphere(PrevAtmosphere);
					CaptureComp->ShowFlags.SetFog(PrevFog);
					CaptureComp->ShowFlags.SetVolumetricFog(PrevVolumetricFog);
					CaptureComp->ShowFlags.SetCloud(PrevCloud);
				}
			}
		};
		const uint32 ShowFlagsKey = (CaptureComp->ShowFlags.SubsurfaceScattering ? 1u : 0u) |
			(CaptureComp->ShowFlags.ContactShadows ? 2u : 0u) |
			(CaptureComp->ShowFlags.Specular ? 4u : 0u) |
			(bEnableHairStrands ? 8u : 0u) |
			(bDisableEnvironmentBackdrop ? 16u : 0u);

		const float ClampedOrthoOrFov = bOrthographic ? OutFrame.OrthoWidth : OutFrame.FovDeg;
		auto ComputeTightOrthoFar = [&]() -> float
		{
			if (!bOrthographic) return -1.0f;
			const FVector CamFwd = FRotationMatrix(CamRot).GetScaledAxis(EAxis::X);
			FBox CompsUnionBox(ForceInit);
			for (UPrimitiveComponent* C : ExpandedComps)
			{
				if (!C) continue;
				const FBox CB = C->Bounds.GetBox();
				if (CB.IsValid && !CB.Min.ContainsNaN() && !CB.Max.ContainsNaN())
				{
					CompsUnionBox += CB;
				}
			}
			if (!CompsUnionBox.IsValid) return -1.0f;
			const FVector BoxCenter = CompsUnionBox.GetCenter();
			const FVector BoxExt = CompsUnionBox.GetExtent();
			const double CenterDepth = FVector::DotProduct(BoxCenter - CamLoc, CamFwd);
			const double HalfProj =
				FMath::Abs(CamFwd.X) * BoxExt.X +
				FMath::Abs(CamFwd.Y) * BoxExt.Y +
				FMath::Abs(CamFwd.Z) * BoxExt.Z;
			const double MaxSpan = FMath::Max(CompsUnionBox.GetSize().GetMax(), static_cast<double>(OutFrame.OrthoWidth));
			const double TightFar = FMath::Max(CenterDepth + HalfProj + FMath::Max(MaxSpan * 2.0, 250.0), 400.0);
			return (TightFar < 100000.0) ? static_cast<float>(TightFar) : -1.0f;
		};
		const float ActiveOrthoFar = ComputeTightOrthoFar();
		MarkCameraCutIfViewChanged(ExpandedComps, CamLoc, CamRot, bOrthographic, ClampedOrthoOrFov, ShowFlagsKey, ActiveOrthoFar);
		CaptureComp->ProjectionType = bOrthographic ? ECameraProjectionMode::Orthographic : ECameraProjectionMode::Perspective;
		if (bOrthographic)
		{
			CaptureComp->OrthoWidth = OutFrame.OrthoWidth;
			CaptureComp->MaxViewDistanceOverride = ActiveOrthoFar;
		}
		else
		{
			CaptureComp->FOVAngle = OutFrame.FovDeg;
			CaptureComp->MaxViewDistanceOverride = -1.0f;
		}
		FScopedIntCVarOverrides ScopedHairGBuf(/*bInFlushBeforeAndAfter=*/false);
		if (bEnableHairStrands)
		{
			// UE 5.9 HairStrandsComposition.cpp:746-750 only populates GBufferA (Normal) and GBufferC (BaseColor)
			// for SceneCapture when r.HairStrands.WriteGBufferData == 3.
			ScopedHairGBuf.OverrideInt(TEXT("r.HairStrands.WriteGBufferData"), 3);
		}
		CaptureComp->ShowFlags.SetHair(bEnableHairStrands);
		if (bDisableEnvironmentBackdrop)
		{
			// Guarantee pure black (0,0,0) cleared background on maps with SkyAtmosphere, ExponentialHeightFog,
			// VolumetricFog (eliminating StateFrameIndexMod8 jitter), or VolumetricCloud while keeping SkyLighting & lights ON.
			CaptureComp->ShowFlags.SetAtmosphere(false);
			CaptureComp->ShowFlags.SetFog(false);
			CaptureComp->ShowFlags.SetVolumetricFog(false);
			CaptureComp->ShowFlags.SetCloud(false);
		}
		CaptureComp->SetWorldLocationAndRotation(CamLoc, CamRot);
		CaptureComp->PrimitiveRenderMode = ESceneCapturePrimitiveRenderMode::PRM_UseShowOnlyList;
		CaptureComp->ClearShowOnlyComponents();
		for (UPrimitiveComponent* C : ExpandedComps)
		{
			if (C) CaptureComp->ShowOnlyComponent(C);
		}

		const FReadSurfaceDataFlags RawFloatFlags(RCM_MinMax, CubeFace_MAX);
		FTextureRenderTargetResource* RTRes = FloatRT->GameThread_GetRenderTargetResource();
		if (!RTRes)
		{
			return false;
		}

		auto CapturePass = [&](ESceneCaptureSource Source, TArray<FLinearColor>& Dst) -> bool
		{
			CaptureComp->CaptureSource = Source;
			CaptureComp->CaptureScene();
			FlushRenderingCommands();
			return RTRes->ReadLinearColorPixels(Dst, RawFloatFlags) && Dst.Num() == Resolution * Resolution;
		};

		bool bOk = false;
		bool bAlreadyCapturedHdrFromColorDepth = false;
		if (bEnableHairStrands)
		{
			// UE 5.9 SceneRendering.cpp:3502 selects ERendererOutput::DepthPrepassOnly for SCS_SceneDepth, causing
			// DeferredShadingRenderer.cpp:2297 to skip HairStrands composition (RendererOutput != FinalSceneColor).
			// SCS_SceneColorSceneDepth runs FinalSceneColor (SceneCapturePixelShader.usf:46) and outputs
			// RGB=SceneColorHDR, A=SceneDepth WITH composited HairStrands in a single pass!
			TArray<FLinearColor> ColorAndDepth;
			bOk = CapturePass(ESceneCaptureSource::SCS_SceneColorSceneDepth, ColorAndDepth);
			if (bOk)
			{
				const int32 NumPx = ColorAndDepth.Num();
				OutFrame.DepthPixels.SetNumUninitialized(NumPx);
				if (bCaptureHdrColor)
				{
					OutFrame.HdrColorPixels.SetNumUninitialized(NumPx);
					bAlreadyCapturedHdrFromColorDepth = true;
				}
				for (int32 i = 0; i < NumPx; ++i)
				{
					const FLinearColor& CD = ColorAndDepth[i];
					OutFrame.DepthPixels[i] = FLinearColor(CD.A, 0.0f, 0.0f, 0.0f);
					if (bCaptureHdrColor)
					{
						OutFrame.HdrColorPixels[i] = FLinearColor(CD.R, CD.G, CD.B, 1.0f);
					}
				}
			}
		}
		else
		{
			bOk = CapturePass(ESceneCaptureSource::SCS_SceneDepth, OutFrame.DepthPixels);
		}
		if (bOk && bOrthographic)
		{
			// UE 5.9 SceneCaptureRendering.cpp:1238: when MaxViewDistanceOverride <= 0, OrthoFarPlane defaults to
			// UE_FLOAT_HUGE_DISTANCE / 4.0 (262,144 cm). Remap cleared far-plane background pixels unconditionally
			// to 1.0e8f (matching SoftwareRasterizeAovFrame) so downstream foreground/background gates stay exact.
			const float EffectiveOrthoFar = (ActiveOrthoFar > 0.0f) ? ActiveOrthoFar : static_cast<float>(UE_FLOAT_HUGE_DISTANCE / 4.0);
			const float BgThreshold = EffectiveOrthoFar * 0.999f;
			for (FLinearColor& D : OutFrame.DepthPixels)
			{
				if (!FMath::IsFinite(D.R) || D.R >= BgThreshold)
				{
					D.R = 1.0e8f;
				}
			}
		}
		if (bOk)
		{
			bOk = CapturePass(ESceneCaptureSource::SCS_Normal, OutFrame.NormalPixels);
		}
		if (bOk)
		{
			// CaptureScene() executed FScene::Update() -> SkeletalMeshUpdater->Submit() -> FGPUSkinCache::Dispatch()
			// for all rendered components, so they no longer need an extra dispatch pass before VRAM readback.
			for (UPrimitiveComponent* C : ExpandedComps)
			{
				if (C)
				{
					PendingGpuSkinDispatchComps.Remove(C);
					DispatchedSinceInvalidateAll.Add(C);
				}
			}
		}
		if (bOk && bCaptureBaseColor)
		{
			bOk = CapturePass(ESceneCaptureSource::SCS_BaseColor, OutFrame.BaseColorPixels);
		}
		if (bOk && bCaptureHdrColor && !bAlreadyCapturedHdrFromColorDepth)
		{
			bOk = CapturePass(ESceneCaptureSource::SCS_SceneColorHDR, OutFrame.HdrColorPixels);
		}
		return bOk;
	}

	void FCaptureSession::WarmupVirtualTextures(
		const TArray<UPrimitiveComponent*>& ShowOnlyComps,
		const FVector& CamLoc,
		const FRotator& CamRot,
		bool bOrthographic,
		float OrthoWidthOrFov,
		int32 WarmupTicks,
		bool bEnableHairStrands)
	{
		if (!HasHardwareRhi()) return;

		TArray<UPrimitiveComponent*> ExpandedComps;
		ExpandShowOnlyComponentsForGeometryCollections(World, ShowOnlyComps, ExpandedComps);

		const bool PrevHair = CaptureComp->ShowFlags.Hair != 0;
		const uint32 ShowFlagsKey = (CaptureComp->ShowFlags.SubsurfaceScattering ? 1u : 0u) |
			(CaptureComp->ShowFlags.ContactShadows ? 2u : 0u) |
			(CaptureComp->ShowFlags.Specular ? 4u : 0u) |
			(bEnableHairStrands ? 8u : 0u);
		const float SafeOrthoOrFov = bOrthographic ? FMath::Max(OrthoWidthOrFov, 2.0f) : FMath::Clamp(OrthoWidthOrFov, 10.0f, 85.0f);
		float WarmupOrthoFar = -1.0f;
		if (bOrthographic)
		{
			const FVector CamFwd = FRotationMatrix(CamRot).GetScaledAxis(EAxis::X);
			FBox CompsUnionBox(ForceInit);
			for (UPrimitiveComponent* C : ExpandedComps)
			{
				if (!C) continue;
				const FBox CB = C->Bounds.GetBox();
				if (CB.IsValid && !CB.Min.ContainsNaN() && !CB.Max.ContainsNaN())
				{
					CompsUnionBox += CB;
				}
			}
			if (CompsUnionBox.IsValid)
			{
				const FVector BoxCenter = CompsUnionBox.GetCenter();
				const FVector BoxExt = CompsUnionBox.GetExtent();
				const double CenterDepth = FVector::DotProduct(BoxCenter - CamLoc, CamFwd);
				const double HalfProj =
					FMath::Abs(CamFwd.X) * BoxExt.X +
					FMath::Abs(CamFwd.Y) * BoxExt.Y +
					FMath::Abs(CamFwd.Z) * BoxExt.Z;
				const double MaxSpan = FMath::Max(CompsUnionBox.GetSize().GetMax(), static_cast<double>(SafeOrthoOrFov));
				const double TightFar = FMath::Max(CenterDepth + HalfProj + FMath::Max(MaxSpan * 2.0, 250.0), 400.0);
				WarmupOrthoFar = (TightFar < 100000.0) ? static_cast<float>(TightFar) : -1.0f;
			}
		}
		MarkCameraCutIfViewChanged(ExpandedComps, CamLoc, CamRot, bOrthographic, SafeOrthoOrFov, ShowFlagsKey, WarmupOrthoFar);
		CaptureComp->ProjectionType = bOrthographic ? ECameraProjectionMode::Orthographic : ECameraProjectionMode::Perspective;
		if (bOrthographic) CaptureComp->OrthoWidth = SafeOrthoOrFov;
		else CaptureComp->FOVAngle = SafeOrthoOrFov;
		CaptureComp->MaxViewDistanceOverride = WarmupOrthoFar;
		CaptureComp->ShowFlags.SetHair(bEnableHairStrands);
		CaptureComp->SetWorldLocationAndRotation(CamLoc, CamRot);
		CaptureComp->PrimitiveRenderMode = ESceneCapturePrimitiveRenderMode::PRM_UseShowOnlyList;
		CaptureComp->ClearShowOnlyComponents();
		for (UPrimitiveComponent* C : ExpandedComps)
		{
			if (C) CaptureComp->ShowOnlyComponent(C);
		}
		CaptureComp->bOverrideVirtualTextureThrottle = true;
		CaptureComp->CaptureSource = ESceneCaptureSource::SCS_SceneColorHDR;
		const int32 SafeTicks = FMath::Clamp(WarmupTicks, 1, 16);
		for (int32 t = 0; t < SafeTicks; ++t)
		{
			CaptureComp->CaptureScene();
			FlushRenderingCommands();
		}
		CaptureComp->ShowFlags.SetHair(PrevHair);
	}

	bool FCaptureSession::CaptureHdrPassWithShowFlags(
		const TArray<UPrimitiveComponent*>& ShowOnlyComps,
		const FVector& CamLoc,
		const FRotator& CamRot,
		bool bOrthographic,
		float OrthoWidthOrFov,
		const FCaptureShowFlagOverrides& Flags,
		TArray<FLinearColor>& OutHdrPixels)
	{
		OutHdrPixels.Reset();
		if (!HasHardwareRhi()) return false;

		FTextureRenderTargetResource* RTRes = FloatRT->GameThread_GetRenderTargetResource();
		if (!RTRes) return false;

		const bool PrevSss = CaptureComp->ShowFlags.SubsurfaceScattering != 0;
		const bool PrevCs = CaptureComp->ShowFlags.ContactShadows != 0;
		const bool PrevSpec = CaptureComp->ShowFlags.Specular != 0;
		const bool PrevHair = CaptureComp->ShowFlags.Hair != 0;

		TArray<UPrimitiveComponent*> ExpandedComps;
		ExpandShowOnlyComponentsForGeometryCollections(World, ShowOnlyComps, ExpandedComps);

		const uint32 ShowFlagsKey = (Flags.bSubsurfaceScattering ? 1u : 0u) |
			(Flags.bContactShadows ? 2u : 0u) |
			(Flags.bSpecular ? 4u : 0u) |
			(Flags.bEnableHairStrands ? 8u : 0u);
		const float SafeOrthoOrFov = bOrthographic ? FMath::Max(OrthoWidthOrFov, 2.0f) : FMath::Clamp(OrthoWidthOrFov, 10.0f, 85.0f);
		float ActiveOrthoFar = -1.0f;
		if (bOrthographic)
		{
			// Match CaptureAovFrame's tight OrthoFarPlane so reverse-Z depth precision stays sharp during ContactShadows raymarching
			const FVector CamFwd = FRotationMatrix(CamRot).GetScaledAxis(EAxis::X);
			FBox CompsUnionBox(ForceInit);
			for (UPrimitiveComponent* C : ExpandedComps)
			{
				if (!C) continue;
				const FBox CB = C->Bounds.GetBox();
				if (CB.IsValid && !CB.Min.ContainsNaN() && !CB.Max.ContainsNaN())
				{
					CompsUnionBox += CB;
				}
			}
			if (CompsUnionBox.IsValid)
			{
				const FVector BoxCenter = CompsUnionBox.GetCenter();
				const FVector BoxExt = CompsUnionBox.GetExtent();
				const double CenterDepth = FVector::DotProduct(BoxCenter - CamLoc, CamFwd);
				const double HalfProj =
					FMath::Abs(CamFwd.X) * BoxExt.X +
					FMath::Abs(CamFwd.Y) * BoxExt.Y +
					FMath::Abs(CamFwd.Z) * BoxExt.Z;
				const double MaxSpan = FMath::Max(CompsUnionBox.GetSize().GetMax(), static_cast<double>(SafeOrthoOrFov));
				const double TightFar = FMath::Max(CenterDepth + HalfProj + FMath::Max(MaxSpan * 2.0, 250.0), 400.0);
				ActiveOrthoFar = (TightFar < 100000.0) ? static_cast<float>(TightFar) : -1.0f;
			}
		}
		MarkCameraCutIfViewChanged(ExpandedComps, CamLoc, CamRot, bOrthographic, SafeOrthoOrFov, ShowFlagsKey, ActiveOrthoFar);
		CaptureComp->ProjectionType = bOrthographic ? ECameraProjectionMode::Orthographic : ECameraProjectionMode::Perspective;
		if (bOrthographic)
		{
			CaptureComp->OrthoWidth = SafeOrthoOrFov;
			CaptureComp->MaxViewDistanceOverride = ActiveOrthoFar;
		}
		else
		{
			CaptureComp->FOVAngle = SafeOrthoOrFov;
			CaptureComp->MaxViewDistanceOverride = -1.0f;
		}
		CaptureComp->SetWorldLocationAndRotation(CamLoc, CamRot);
		CaptureComp->PrimitiveRenderMode = ESceneCapturePrimitiveRenderMode::PRM_UseShowOnlyList;
		CaptureComp->ClearShowOnlyComponents();
		for (UPrimitiveComponent* C : ExpandedComps)
		{
			if (C) CaptureComp->ShowOnlyComponent(C);
		}

		// UE 5.9 SceneCaptureRendering.cpp never translates EngineShowFlags.Specular=false into
		// FSceneView::SpecularOverrideParameter (only UGameViewportClient::Draw does). Inject a scoped
		// view extension on CaptureComp->SceneViewExtensions so Specular=false genuinely zeroes specular!
		class FDisableSpecularCaptureViewExtension final : public ISceneViewExtension
		{
		public:
			virtual void SetupView(FSceneViewFamily& InViewFamily, FSceneView& InView) override
			{
				InView.SpecularOverrideParameter = FVector4f(0.0f, 0.0f, 0.0f, 0.0f);
			}
			virtual bool IsActiveThisFrame(const FSceneViewExtensionContext& Context) const override { return true; }
		};
		TSharedPtr<ISceneViewExtension, ESPMode::ThreadSafe> SpecularDisableExt;
		if (!Flags.bSpecular)
		{
			SpecularDisableExt = MakeShared<FDisableSpecularCaptureViewExtension, ESPMode::ThreadSafe>();
			CaptureComp->SceneViewExtensions.Add(SpecularDisableExt);
		}
		ON_SCOPE_EXIT
		{
			if (SpecularDisableExt.IsValid() && CaptureComp.IsValid())
			{
				CaptureComp->SceneViewExtensions.RemoveAll([&SpecularDisableExt](const TWeakPtr<ISceneViewExtension, ESPMode::ThreadSafe>& WeakExt)
				{
					TSharedPtr<ISceneViewExtension, ESPMode::ThreadSafe> Pinned = WeakExt.Pin();
					return !Pinned.IsValid() || Pinned.Get() == SpecularDisableExt.Get();
				});
			}
		};

		CaptureComp->bOverrideVirtualTextureThrottle = true;
		CaptureComp->ShowFlags.SetSubsurfaceScattering(Flags.bSubsurfaceScattering);
		CaptureComp->ShowFlags.SetContactShadows(Flags.bContactShadows);
		CaptureComp->ShowFlags.SetSpecular(Flags.bSpecular);
		CaptureComp->ShowFlags.SetHair(Flags.bEnableHairStrands);
		CaptureComp->CaptureSource = ESceneCaptureSource::SCS_SceneColorHDR;

		if (Flags.bWarmupVirtualTextures)
		{
			for (int32 w = 0; w < 4; ++w)
			{
				CaptureComp->CaptureScene();
				FlushRenderingCommands();
			}
		}

		CaptureComp->CaptureScene();
		FlushRenderingCommands();

		const FReadSurfaceDataFlags RawFloatFlags(RCM_MinMax, CubeFace_MAX);
		const bool bOk = RTRes->ReadLinearColorPixels(OutHdrPixels, RawFloatFlags) && OutHdrPixels.Num() == Resolution * Resolution;

		CaptureComp->ShowFlags.SetSubsurfaceScattering(PrevSss);
		CaptureComp->ShowFlags.SetContactShadows(PrevCs);
		CaptureComp->ShowFlags.SetSpecular(PrevSpec);
		CaptureComp->ShowFlags.SetHair(PrevHair);
		return bOk;
	}

	bool FCaptureSession::CaptureBufferVisualizationPass(
		const TArray<UPrimitiveComponent*>& ShowOnlyComps,
		const FVector& CamLoc,
		const FRotator& CamRot,
		bool bOrthographic,
		float OrthoWidthOrFov,
		FName BufferVisName,
		TArray<FLinearColor>& OutPixels)
	{
		OutPixels.Reset();
		if (!HasHardwareRhi() || BufferVisName.IsNone())
		{
			return false;
		}

		FTextureRenderTargetResource* RTRes = FloatRT->GameThread_GetRenderTargetResource();
		if (!RTRes)
		{
			return false;
		}

		UMaterialInterface* VisMat = nullptr;
		if (GetBufferVisualizationData().IsInitialized())
		{
			VisMat = GetBufferVisualizationData().GetMaterial(BufferVisName);
		}
		if (!VisMat)
		{
			const FString AssetPath = FString::Printf(TEXT("/Engine/BufferVisualization/%s.%s"), *BufferVisName.ToString(), *BufferVisName.ToString());
			VisMat = LoadObject<UMaterialInterface>(nullptr, *AssetPath);
		}
		if (!VisMat)
		{
			return false;
		}
#if WITH_EDITOR
		VisMat->EnsureIsComplete();
#endif

		TArray<UPrimitiveComponent*> ExpandedComps;
		ExpandShowOnlyComponentsForGeometryCollections(World, ShowOnlyComps, ExpandedComps);

		const float SafeOrthoOrFov = bOrthographic ? FMath::Max(OrthoWidthOrFov, 2.0f) : FMath::Clamp(OrthoWidthOrFov, 10.0f, 85.0f);
		float ActiveOrthoFar = -1.0f;
		if (bOrthographic)
		{
			const FVector CamFwd = FRotationMatrix(CamRot).GetScaledAxis(EAxis::X);
			FBox CompsUnionBox(ForceInit);
			for (UPrimitiveComponent* C : ExpandedComps)
			{
				if (!C) continue;
				const FBox CB = C->Bounds.GetBox();
				if (CB.IsValid && !CB.Min.ContainsNaN() && !CB.Max.ContainsNaN())
				{
					CompsUnionBox += CB;
				}
			}
			if (CompsUnionBox.IsValid)
			{
				const FVector BoxCenter = CompsUnionBox.GetCenter();
				const FVector BoxExt = CompsUnionBox.GetExtent();
				const double CenterDepth = FVector::DotProduct(BoxCenter - CamLoc, CamFwd);
				const double HalfProj =
					FMath::Abs(CamFwd.X) * BoxExt.X +
					FMath::Abs(CamFwd.Y) * BoxExt.Y +
					FMath::Abs(CamFwd.Z) * BoxExt.Z;
				const double MaxSpan = FMath::Max(CompsUnionBox.GetSize().GetMax(), static_cast<double>(SafeOrthoOrFov));
				const double TightFar = FMath::Max(CenterDepth + HalfProj + FMath::Max(MaxSpan * 2.0, 250.0), 400.0);
				ActiveOrthoFar = (TightFar < 100000.0) ? static_cast<float>(TightFar) : -1.0f;
			}
		}

		// Save PostProcessSettings & ShowFlags so BL_SceneColorAfterDOF buffer visualization (e.g. Roughness.uasset)
		// runs with exact 1.0x linear gain (EV100=0 when ExtendDefaultLuminanceRange!=0, 1.0 in legacy mode)
		// and zero bloom/vignette/ColorGrading/LocalExposure/FilmGrain/SceneColorTint distortion from unbound world APostProcessVolumes.
		const FPostProcessSettings SavedPP = CaptureComp->PostProcessSettings;
		const bool PrevPostProc = CaptureComp->ShowFlags.PostProcessing != 0;
		const bool PrevBloom = CaptureComp->ShowFlags.Bloom != 0;
		const bool PrevEyeAdapt = CaptureComp->ShowFlags.EyeAdaptation != 0;
		const bool PrevVignette = CaptureComp->ShowFlags.Vignette != 0;
		const bool PrevGrain = CaptureComp->ShowFlags.Grain != 0;
		const bool PrevColorGrading = CaptureComp->ShowFlags.ColorGrading != 0;
		const bool PrevLocalExposure = CaptureComp->ShowFlags.LocalExposure != 0;
		const bool PrevFringe = CaptureComp->ShowFlags.SceneColorFringe != 0;
		ON_SCOPE_EXIT
		{
			if (CaptureComp.IsValid())
			{
				CaptureComp->PostProcessSettings = SavedPP;
				CaptureComp->ShowFlags.SetPostProcessing(PrevPostProc);
				CaptureComp->ShowFlags.SetBloom(PrevBloom);
				CaptureComp->ShowFlags.SetEyeAdaptation(PrevEyeAdapt);
				CaptureComp->ShowFlags.SetVignette(PrevVignette);
				CaptureComp->ShowFlags.SetGrain(PrevGrain);
				CaptureComp->ShowFlags.SetColorGrading(PrevColorGrading);
				CaptureComp->ShowFlags.SetLocalExposure(PrevLocalExposure);
				CaptureComp->ShowFlags.SetSceneColorFringe(PrevFringe);
			}
		};

		const IConsoleVariable* ExtendLumVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.DefaultFeature.AutoExposure.ExtendDefaultLuminanceRange"));
		const bool bExtendedLuminance = (!ExtendLumVar || ExtendLumVar->GetInt() != 0);
		const float NeutralExposureLock = bExtendedLuminance ? 0.0f : 1.0f;

		CaptureComp->PostProcessSettings.bOverride_AutoExposureMethod = true;
		CaptureComp->PostProcessSettings.AutoExposureMethod = EAutoExposureMethod::AEM_Manual;
		CaptureComp->PostProcessSettings.bOverride_AutoExposureBias = true;
		CaptureComp->PostProcessSettings.AutoExposureBias = 0.0f;
		CaptureComp->PostProcessSettings.bOverride_AutoExposureMinBrightness = true;
		CaptureComp->PostProcessSettings.AutoExposureMinBrightness = NeutralExposureLock;
		CaptureComp->PostProcessSettings.bOverride_AutoExposureMaxBrightness = true;
		CaptureComp->PostProcessSettings.AutoExposureMaxBrightness = NeutralExposureLock;
		CaptureComp->PostProcessSettings.bOverride_BloomIntensity = true;
		CaptureComp->PostProcessSettings.BloomIntensity = 0.0f;
		CaptureComp->PostProcessSettings.bOverride_VignetteIntensity = true;
		CaptureComp->PostProcessSettings.VignetteIntensity = 0.0f;
		CaptureComp->PostProcessSettings.bOverride_SceneColorTint = true;
		CaptureComp->PostProcessSettings.SceneColorTint = FLinearColor::White;
		CaptureComp->PostProcessSettings.bOverride_Sharpen = true;
		CaptureComp->PostProcessSettings.Sharpen = 0.0f;
		CaptureComp->PostProcessSettings.bOverride_FilmGrainIntensity = true;
		CaptureComp->PostProcessSettings.FilmGrainIntensity = 0.0f;
		CaptureComp->PostProcessSettings.WeightedBlendables.Array.Reset();
		CaptureComp->PostProcessSettings.AddBlendable(VisMat, 1.0f);

		CaptureComp->ShowFlags.SetPostProcessing(true);
		CaptureComp->ShowFlags.SetBloom(false);
		CaptureComp->ShowFlags.SetEyeAdaptation(false);
		CaptureComp->ShowFlags.SetVignette(false);
		CaptureComp->ShowFlags.SetGrain(false);
		CaptureComp->ShowFlags.SetColorGrading(false);
		CaptureComp->ShowFlags.SetLocalExposure(false);
		CaptureComp->ShowFlags.SetSceneColorFringe(false);

		const uint32 ShowFlagsKey = 0x4000u ^ GetTypeHash(BufferVisName);
		MarkCameraCutIfViewChanged(ExpandedComps, CamLoc, CamRot, bOrthographic, SafeOrthoOrFov, ShowFlagsKey, ActiveOrthoFar);
		CaptureComp->ProjectionType = bOrthographic ? ECameraProjectionMode::Orthographic : ECameraProjectionMode::Perspective;
		if (bOrthographic)
		{
			CaptureComp->OrthoWidth = SafeOrthoOrFov;
			CaptureComp->MaxViewDistanceOverride = ActiveOrthoFar;
		}
		else
		{
			CaptureComp->FOVAngle = SafeOrthoOrFov;
			CaptureComp->MaxViewDistanceOverride = -1.0f;
		}
		CaptureComp->SetWorldLocationAndRotation(CamLoc, CamRot);
		CaptureComp->PrimitiveRenderMode = ESceneCapturePrimitiveRenderMode::PRM_UseShowOnlyList;
		CaptureComp->ClearShowOnlyComponents();
		for (UPrimitiveComponent* C : ExpandedComps)
		{
			if (C) CaptureComp->ShowOnlyComponent(C);
		}

		CaptureComp->CaptureSource = ESceneCaptureSource::SCS_FinalColorHDR;
		CaptureComp->CaptureScene();
		FlushRenderingCommands();

		const FReadSurfaceDataFlags RawFloatFlags(RCM_MinMax, CubeFace_MAX);
		return RTRes->ReadLinearColorPixels(OutPixels, RawFloatFlags) && OutPixels.Num() == Resolution * Resolution;
	}

	void FCaptureSession::SoftwareRasterizeAovFrame(
		const TArray<const FActualGpuMeshReadbackData*>& Meshes,
		const FVector& CamLoc,
		const FRotator& CamRot,
		bool bOrthographic,
		float OrthoWidthOrFov,
		int32 Res,
		FAovFrame& OutFrame)
	{
		OutFrame = FAovFrame();
		if (Res <= 0)
		{
			return;
		}
		OutFrame.Width = Res;
		OutFrame.Height = Res;
		OutFrame.bOrthographic = bOrthographic;
		OutFrame.OrthoWidth = bOrthographic ? FMath::Max(OrthoWidthOrFov, 2.0f) : 100.0f;
		OutFrame.FovDeg = bOrthographic ? 28.0f : FMath::Clamp(OrthoWidthOrFov, 10.0f, 85.0f);
		OutFrame.CamLoc = CamLoc;
		OutFrame.CamRot = CamRot;

		const int32 TotalPx = Res * Res;
		OutFrame.DepthPixels.Init(FLinearColor(1.0e8f, 0.0f, 0.0f, 0.0f), TotalPx);
		OutFrame.NormalPixels.Init(FLinearColor(0.0f, 0.0f, 0.0f, 0.0f), TotalPx);
		OutFrame.BaseColorPixels.Init(FLinearColor(0.0f, 0.0f, 0.0f, 0.0f), TotalPx);
		OutFrame.HdrColorPixels.Init(FLinearColor(0.0f, 0.0f, 0.0f, 0.0f), TotalPx);

		const FRotationMatrix CamBasis(CamRot);
		const FVector CamFwd = CamBasis.GetScaledAxis(EAxis::X);
		const FVector CamRight = CamBasis.GetScaledAxis(EAxis::Y);
		const FVector CamUp = CamBasis.GetScaledAxis(EAxis::Z);
		const double HalfOrtho = static_cast<double>(OutFrame.OrthoWidth) * 0.5;
		const double TanHalfFov = FMath::Tan(FMath::DegreesToRadians(static_cast<double>(OutFrame.FovDeg) * 0.5));
		constexpr double NearClipCm = 0.5;

		struct FClipVert
		{
			double Rx = 0.0, Ry = 0.0, Depth = 0.0;
			FVector Normal = FVector::UpVector;
		};

		auto RasterizeClippedTri = [&](const FClipVert& V0, const FClipVert& V1, const FClipVert& V2, bool bTwoSided)
		{
			auto ProjectClipVert = [&](const FClipVert& V, double& OutPx, double& OutPy) -> bool
			{
				if (!FMath::IsFinite(V.Rx) || !FMath::IsFinite(V.Ry) || !FMath::IsFinite(V.Depth) || V.Depth < NearClipCm) return false;
				const double Denom = bOrthographic ? FMath::Max(HalfOrtho, 1.0e-4) : FMath::Max(V.Depth * TanHalfFov, 1.0e-4);
				const double UNdc = V.Rx / Denom;
				const double VNdc = V.Ry / Denom;
				OutPx = (UNdc * 0.5 + 0.5) * static_cast<double>(Res) - 0.5;
				OutPy = (0.5 - VNdc * 0.5) * static_cast<double>(Res) - 0.5;
				return FMath::IsFinite(OutPx) && FMath::IsFinite(OutPy);
			};

			double X0, Y0, X1, Y1, X2, Y2;
			if (!ProjectClipVert(V0, X0, Y0) || !ProjectClipVert(V1, X1, Y1) || !ProjectClipVert(V2, X2, Y2)) return;

			const double Area = (X1 - X0) * (Y2 - Y0) - (Y1 - Y0) * (X2 - X0);
			if (!FMath::IsFinite(Area) || FMath::Abs(Area) < 1.0e-5) return;
			// Match UE 5.9 D3D12 hardware back-face culling (FrontCounterClockwise=FALSE in Y-down screen space:
			// outward front faces with Dot(Cross(P2-P0, P1-P0), -CamFwd) > 0 project to clockwise Area < 0).
			if (!bTwoSided && Area > 0.0) return;
			const double InvArea = 1.0 / Area;

			const double MaxCoord = static_cast<double>(Res - 1);
			const double MinXd = FMath::Min3(X0, X1, X2);
			const double MaxXd = FMath::Max3(X0, X1, X2);
			const double MinYd = FMath::Min3(Y0, Y1, Y2);
			const double MaxYd = FMath::Max3(Y0, Y1, Y2);
			if (MaxXd < 0.0 || MinXd > MaxCoord || MaxYd < 0.0 || MinYd > MaxCoord) return;

			const int32 MinX = FMath::FloorToInt32(FMath::Clamp(MinXd, 0.0, MaxCoord));
			const int32 MaxX = FMath::CeilToInt32(FMath::Clamp(MaxXd, 0.0, MaxCoord));
			const int32 MinY = FMath::FloorToInt32(FMath::Clamp(MinYd, 0.0, MaxCoord));
			const int32 MaxY = FMath::CeilToInt32(FMath::Clamp(MaxYd, 0.0, MaxCoord));

			const double InvZ0 = 1.0 / V0.Depth;
			const double InvZ1 = 1.0 / V1.Depth;
			const double InvZ2 = 1.0 / V2.Depth;

			for (int32 Py = MinY; Py <= MaxY; ++Py)
			{
				for (int32 Px = MinX; Px <= MaxX; ++Px)
				{
					const double W0 = ((X1 - Px) * (Y2 - Py) - (Y1 - Py) * (X2 - Px)) * InvArea;
					const double W1 = ((X2 - Px) * (Y0 - Py) - (Y2 - Py) * (X0 - Px)) * InvArea;
					const double W2 = 1.0 - W0 - W1;
					if (W0 < -1.0e-4 || W1 < -1.0e-4 || W2 < -1.0e-4) continue;

					double DepthCmD = 0.0;
					FVector InterpN;
					if (bOrthographic)
					{
						DepthCmD = W0 * V0.Depth + W1 * V1.Depth + W2 * V2.Depth;
						InterpN = (V0.Normal * W0 + V1.Normal * W1 + V2.Normal * W2).GetSafeNormal();
					}
					else
					{
						const double InvZ = W0 * InvZ0 + W1 * InvZ1 + W2 * InvZ2;
						if (InvZ <= 1.0e-9) continue;
						DepthCmD = 1.0 / InvZ;
						InterpN = (V0.Normal * (W0 * InvZ0) + V1.Normal * (W1 * InvZ1) + V2.Normal * (W2 * InvZ2)).GetSafeNormal();
					}
					const float DepthCm = static_cast<float>(DepthCmD);
					if (!FMath::IsFinite(DepthCm) || DepthCm <= 0.5f) continue;

					const int32 PIdx = Py * Res + Px;
					if (DepthCm < OutFrame.DepthPixels[PIdx].R)
					{
						OutFrame.DepthPixels[PIdx].R = DepthCm;
						OutFrame.NormalPixels[PIdx] = FLinearColor(static_cast<float>(InterpN.X), static_cast<float>(InterpN.Y), static_cast<float>(InterpN.Z), 1.0f);
						OutFrame.BaseColorPixels[PIdx] = FLinearColor(0.32f, 0.34f, 0.38f, 1.0f);
						const float Shade = FMath::Clamp(0.20f + 0.70f * FMath::Max(0.0f, static_cast<float>(FVector::DotProduct(InterpN, -CamFwd))), 0.0f, 1.0f);
						OutFrame.HdrColorPixels[PIdx] = FLinearColor(Shade * 0.45f, Shade * 0.47f, Shade * 0.50f, 1.0f);
					}
				}
			}
		};

		for (const FActualGpuMeshReadbackData* Mesh : Meshes)
		{
			if (!Mesh) continue;
			for (int32 t = 0; t + 2 < Mesh->Indices.Num(); t += 3)
			{
				const int32 I0 = static_cast<int32>(Mesh->Indices[t]);
				const int32 I1 = static_cast<int32>(Mesh->Indices[t + 1]);
				const int32 I2 = static_cast<int32>(Mesh->Indices[t + 2]);
				if (!Mesh->WorldPositions.IsValidIndex(I0) || !Mesh->WorldPositions.IsValidIndex(I1) || !Mesh->WorldPositions.IsValidIndex(I2)) continue;
				if ((Mesh->ValidSectionVertexMask.IsValidIndex(I0) && !Mesh->ValidSectionVertexMask[I0]) ||
					(Mesh->ValidSectionVertexMask.IsValidIndex(I1) && !Mesh->ValidSectionVertexMask[I1]) ||
					(Mesh->ValidSectionVertexMask.IsValidIndex(I2) && !Mesh->ValidSectionVertexMask[I2]))
				{
					continue;
				}
				const FVector& P0 = Mesh->WorldPositions[I0];
				const FVector& P1 = Mesh->WorldPositions[I1];
				const FVector& P2 = Mesh->WorldPositions[I2];
				if (P0.ContainsNaN() || P1.ContainsNaN() || P2.ContainsNaN()) continue;

				auto MakeClipVert = [&](const FVector& WPos, int32 Idx) -> FClipVert
				{
					FClipVert CV;
					const FVector Rel = WPos - CamLoc;
					CV.Rx = FVector::DotProduct(Rel, CamRight);
					CV.Ry = FVector::DotProduct(Rel, CamUp);
					CV.Depth = FVector::DotProduct(Rel, CamFwd);
					CV.Normal = Mesh->WorldNormals.IsValidIndex(Idx) ? Mesh->WorldNormals[Idx] : FVector::UpVector;
					return CV;
				};

				const FClipVert InPoly[3] = { MakeClipVert(P0, I0), MakeClipVert(P1, I1), MakeClipVert(P2, I2) };
				FClipVert Clipped[4];
				int32 ClipCount = 0;
				for (int32 e = 0; e < 3; ++e)
				{
					const FClipVert& A = InPoly[e];
					const FClipVert& B = InPoly[(e + 1) % 3];
					const bool bAIn = (A.Depth >= NearClipCm);
					const bool bBIn = (B.Depth >= NearClipCm);
					if (bAIn && ClipCount < 4)
					{
						Clipped[ClipCount++] = A;
					}
					if (bAIn != bBIn && ClipCount < 4)
					{
						const double Alpha = (NearClipCm - A.Depth) / (B.Depth - A.Depth);
						FClipVert Mid;
						Mid.Rx = FMath::Lerp(A.Rx, B.Rx, Alpha);
						Mid.Ry = FMath::Lerp(A.Ry, B.Ry, Alpha);
						Mid.Depth = NearClipCm;
						Mid.Normal = FMath::Lerp(A.Normal, B.Normal, Alpha).GetSafeNormal();
						Clipped[ClipCount++] = Mid;
					}
				}
				if (ClipCount >= 3)
				{
					const int32 TriSeqIdx = t / 3;
					const bool bTriTwoSided = !Mesh->bHasSingleSidedSections ||
						(Mesh->TriangleTwoSidedMask.IsValidIndex(TriSeqIdx) && Mesh->TriangleTwoSidedMask[TriSeqIdx]);
					RasterizeClippedTri(Clipped[0], Clipped[1], Clipped[2], bTriTwoSided);
					if (ClipCount == 4)
					{
						RasterizeClippedTri(Clipped[0], Clipped[2], Clipped[3], bTriTwoSided);
					}
				}
			}
		}
	}

	void FCaptureSession::MarkCameraCutIfViewChanged(
		const TArray<UPrimitiveComponent*>& ShowOnlyComps,
		const FVector& CamLoc,
		const FRotator& CamRot,
		bool bOrthographic,
		float OrthoWidthOrFov,
		uint32 ShowFlagsKey,
		float MaxViewDistanceOverride)
	{
		if (!CaptureComp.IsValid()) return;
		bool bChanged = !bHasLastCaptureView ||
			bLastOrthographic != bOrthographic ||
			!FMath::IsNearlyEqual(LastOrthoOrFov, OrthoWidthOrFov, 1.0e-3f) ||
			!FMath::IsNearlyEqual(LastMaxViewDistanceOverride, MaxViewDistanceOverride, 1.0e-2f) ||
			!LastCamLoc.Equals(CamLoc, 1.0e-2) ||
			!LastCamRot.Equals(CamRot, 1.0e-2) ||
			LastShowFlagsKey != ShowFlagsKey ||
			LastShowOnlyComps.Num() != ShowOnlyComps.Num();
		if (!bChanged)
		{
			for (int32 i = 0; i < ShowOnlyComps.Num(); ++i)
			{
				if (LastShowOnlyComps[i].Get() != ShowOnlyComps[i])
				{
					bChanged = true;
					break;
				}
			}
		}
		if (bChanged)
		{
			CaptureComp->bCameraCutThisFrame = true;
			bHasLastCaptureView = true;
			LastCamLoc = CamLoc;
			LastCamRot = CamRot;
			bLastOrthographic = bOrthographic;
			LastOrthoOrFov = OrthoWidthOrFov;
			LastMaxViewDistanceOverride = MaxViewDistanceOverride;
			LastShowFlagsKey = ShowFlagsKey;
			LastShowOnlyComps.Reset(ShowOnlyComps.Num());
			for (UPrimitiveComponent* C : ShowOnlyComps)
			{
				LastShowOnlyComps.Add(C);
			}
		}
	}

	void FCaptureSession::EnsureComponentSkinCacheReady(USkinnedMeshComponent* Comp)
	{
		if (!Comp || !Comp->GetSkinnedAsset()) return;
		const int32 NumLods = FMath::Max(Comp->GetSkinnedAsset()->GetLODNum(), 1);
		bool bChangedUsage = (Comp->SkinCacheUsage.Num() < NumLods);
		if (!bChangedUsage)
		{
			for (int32 i = 0; i < NumLods; ++i)
			{
				if (Comp->SkinCacheUsage[i] != ESkinCacheUsage::Enabled)
				{
					bChangedUsage = true;
					break;
				}
			}
		}
		if (bChangedUsage)
		{
			const bool bAlreadySaved = SavedSkinCacheUsages.ContainsByPredicate(
				[Comp](const FSavedSkinCacheUsage& Entry) { return Entry.Comp.Get() == Comp; });
			if (!bAlreadySaved)
			{
				SavedSkinCacheUsages.Add({ Comp, Comp->SkinCacheUsage });
			}
			Comp->SkinCacheUsage.Init(ESkinCacheUsage::Enabled, NumLods);
			if (Comp->IsRegistered()) Comp->RecreateRenderState_Concurrent();
			else Comp->MarkRenderStateDirty();
		}
		if (USkinnedMeshComponent* Leader = Comp->LeaderPoseComponent.Get())
		{
			Leader->RefreshFollowerComponents();
			Leader->ClearMotionVector();
		}
		if (USkeletalMeshComponent* Skel = Cast<USkeletalMeshComponent>(Comp))
		{
			if (Skel->GetComponentSpaceTransforms().Num() == 0)
			{
				Skel->RefreshBoneTransforms();
			}
		}
		Comp->ClearMotionVector();
		Comp->UpdateBounds();
		Comp->MarkRenderDynamicDataDirty();
	}

	void QueryTextureStreamingPoolStatsMb(
		float& OutPoolBudgetMb,
		float& OutRequiredMb,
		float& OutOverBudgetMb)
	{
		OutPoolBudgetMb = 0.0f;
		OutRequiredMb = 0.0f;
		OutOverBudgetMb = 0.0f;

		if (IStreamingManager::HasShutdown() || !IStreamingManager::Get().IsTextureStreamingEnabled())
		{
			return;
		}

		const IRenderAssetStreamingManager& TexMgr = IStreamingManager::Get().GetTextureStreamingManager();
		constexpr double BytesToMb = 1.0 / (1024.0 * 1024.0);
		const int64 PoolBytes = TexMgr.GetPoolSize();
		const int64 RequiredBytes = TexMgr.GetRequiredPoolSize();
		const int64 OverBudgetBytes = TexMgr.GetMemoryOverBudget();
		if (PoolBytes > 0)
		{
			OutPoolBudgetMb = static_cast<float>(static_cast<double>(PoolBytes) * BytesToMb);
		}
		if (RequiredBytes > 0)
		{
			OutRequiredMb = static_cast<float>(static_cast<double>(RequiredBytes) * BytesToMb);
		}
		if (OverBudgetBytes > 0)
		{
			OutOverBudgetMb = static_cast<float>(static_cast<double>(OverBudgetBytes) * BytesToMb);
		}
		else if (PoolBytes > 0 && RequiredBytes > PoolBytes)
		{
			OutOverBudgetMb = static_cast<float>(static_cast<double>(RequiredBytes - PoolBytes) * BytesToMb);
		}
	}

	bool DispatchOffscreenPrimaryViewForHairAndParticles(
		UWorld* World,
		const TArray<UPrimitiveComponent*>& OptionalShowOnlyComps,
		const FVector& CamLoc,
		const FRotator& CamRot,
		float FovDegrees)
	{
		if (!IsValid(World) || !World->Scene || GUsingNullRHI || GDynamicRHI == nullptr || !FApp::CanEverRender())
		{
			return false;
		}
		if (IsRunningCommandlet())
		{
			return false;
		}

		// UE 5.9 Engine Invariant (SceneVisibility.cpp:5067 -> HairStrandsInterface.cpp:549):
		// CreateHairStrandsBookmarkParameters(..., /*bComputeVisibleInstances=*/false) runs ProcessGuideInterpolation
		// across Scene->HairStrandsSceneData.RegisteredProxies WORLD-WIDE, ignoring ShowOnlyPrimitives, IsHidden(),
		// IsHiddenEd(), IsVisible(), UGroomComponent subclasses, and actorless registered components! Fail closed if
		// ANY registered GroomComponent (or subclass) in World has a zero-RBF global interpolation RDG crash hazard.
		{
			FGroomBackendHooks GroomHooks;
			const bool bHasGroomHooks = TryGetGroomBackend(GroomHooks);
			const UClass* NativeGroomCls = FindFirstObject<UClass>(TEXT("GroomComponent"), EFindFirstObjectOptions::NativeFirst);
			auto IsGroomPrim = [NativeGroomCls](const UPrimitiveComponent* Prim) -> bool
			{
				if (!IsValid(Prim)) return false;
				return (NativeGroomCls != nullptr && Prim->IsA(NativeGroomCls)) ||
					Prim->GetClass()->GetName().Contains(TEXT("GroomComponent"), ESearchCase::IgnoreCase);
			};
			auto IsUnsafeGroomPrim = [&](UPrimitiveComponent* Prim) -> bool
			{
				if (!IsValid(Prim) || !Prim->IsRegistered() || !IsGroomPrim(Prim)) return false;
				return !bHasGroomHooks || !GroomHooks.HasZeroRbfGlobalInterpCrashHazard ||
					GroomHooks.HasZeroRbfGlobalInterpCrashHazard(Prim, nullptr);
			};
			for (UPrimitiveComponent* Prim : OptionalShowOnlyComps)
			{
				if (IsUnsafeGroomPrim(Prim))
				{
					return false;
				}
			}
			if (NativeGroomCls != nullptr)
			{
				bool bFoundUnsafeInWorld = false;
				ForEachObjectOfClass(NativeGroomCls, [&](UObject* Obj)
				{
					if (bFoundUnsafeInWorld) return;
					UPrimitiveComponent* Prim = Cast<UPrimitiveComponent>(Obj);
					if (IsValid(Prim) && !Prim->IsTemplate() && Prim->IsRegistered() && Prim->GetWorld() == World)
					{
						if (IsUnsafeGroomPrim(Prim))
						{
							bFoundUnsafeInWorld = true;
						}
					}
				}, /*bIncludeDerivedClasses=*/true);
				if (bFoundUnsafeInWorld)
				{
					return false;
				}
			}
			else
			{
				for (TActorIterator<AActor> It(World); It; ++It)
				{
					AActor* Act = *It;
					if (!IsValid(Act)) continue;
					TInlineComponentArray<UPrimitiveComponent*> Prims(Act);
					for (UPrimitiveComponent* Prim : Prims)
					{
						if (IsUnsafeGroomPrim(Prim))
						{
							return false;
						}
					}
				}
			}
		}

		constexpr int32 TinyRes = 64;
		TStrongObjectPtr<UTextureRenderTarget2D> TinyRT(NewObject<UTextureRenderTarget2D>(GetTransientPackage(), NAME_None, RF_Transient));
		TinyRT->RenderTargetFormat = ETextureRenderTargetFormat::RTF_RGBA8;
		TinyRT->ClearColor = FLinearColor::Black;
		TinyRT->bAutoGenerateMips = false;
		TinyRT->InitAutoFormat(TinyRes, TinyRes);
		TinyRT->UpdateResourceImmediate(true);

		FTextureRenderTargetResource* RTRes = TinyRT->GameThread_GetRenderTargetResource();
		if (!RTRes)
		{
			TinyRT->ReleaseResource();
			return false;
		}

		FSceneViewStateReference ViewState;
		ViewState.Allocate(World->GetFeatureLevel());

		ON_SCOPE_EXIT
		{
			FlushRenderingCommands();
			ViewState.Destroy();
			if (TinyRT.IsValid())
			{
				TinyRT->ReleaseResource();
			}
			FlushRenderingCommands();
		};

		FEngineShowFlags ShowFlags(ESFIM_Game);
		ShowFlags.SetHair(true);
		ShowFlags.SetPostProcessing(false);
		ShowFlags.SetLumenGlobalIllumination(false);
		ShowFlags.SetLumenReflections(false);
		ShowFlags.SetDynamicShadows(false);
		ShowFlags.SetAntiAliasing(false);
		ShowFlags.SetTemporalAA(false);
		ShowFlags.SetMotionBlur(false);
		ShowFlags.SetBloom(false);
		ShowFlags.SetVolumetricFog(false);
		ShowFlags.SetAtmosphere(false);
		ShowFlags.SetCloud(false);
		ShowFlags.SetFog(false);
		ShowFlags.SetScreenPercentage(false);

		{
			FSceneViewFamilyContext ViewFamily(
				FSceneViewFamily::ConstructionValues(
					RTRes,
					World->Scene,
					ShowFlags)
				.SetTime(World->GetTime())
				.SetRealtimeUpdate(true)
				.SetResolveScene(false));
			ViewFamily.SetScreenPercentageInterface(new FLegacyScreenPercentageDriver(ViewFamily, 1.0f));

			const float HalfFovRad = FMath::DegreesToRadians(FMath::Clamp(FovDegrees * 0.5f, 5.0f, 80.0f));
			const FMatrix ProjectionMatrix = FReversedZPerspectiveMatrix(HalfFovRad, 1.0f, 1.0f, 1.0f);
			const FMatrix ViewRotationMatrix = FInverseRotationMatrix(CamRot) * FMatrix(
				FPlane(0, 0, 1, 0),
				FPlane(1, 0, 0, 0),
				FPlane(0, 1, 0, 0),
				FPlane(0, 0, 0, 1));

			FSceneViewInitOptions ViewInitOptions;
			ViewInitOptions.ViewFamily = &ViewFamily;
			ViewInitOptions.SetViewRectangle(FIntRect(0, 0, TinyRes, TinyRes));
			ViewInitOptions.ViewOrigin = CamLoc;
			ViewInitOptions.ViewLocation = CamLoc;
			ViewInitOptions.ViewRotation = CamRot;
			ViewInitOptions.ViewRotationMatrix = ViewRotationMatrix;
			ViewInitOptions.ProjectionMatrix = ProjectionMatrix;
			ViewInitOptions.BackgroundColor = FLinearColor::Black;
			ViewInitOptions.SceneViewStateInterface = ViewState.GetReference();
			ViewInitOptions.FOV = FMath::Clamp(FovDegrees, 10.0f, 160.0f);
			ViewInitOptions.DesiredFOV = ViewInitOptions.FOV;
			// Explicitly keep bIsSceneCapture == false so FSceneView::AllowGPUParticleUpdate() returns true
			// and UE 5.9 executes EHairStrandsBookmark::ProcessGuideInterpolation + FXSystem->PreInitViews(true)!
			ViewInitOptions.bIsSceneCapture = false;
			ViewInitOptions.bIsPlanarReflection = false;
			ViewInitOptions.bIsReflectionCapture = false;
			if (World->GetWorldSettings())
			{
				ViewInitOptions.WorldToMetersScale = World->GetWorldSettings()->WorldToMeters;
			}

			if (OptionalShowOnlyComps.Num() > 0)
			{
				TSet<FPrimitiveComponentId> ShowIds;
				for (UPrimitiveComponent* Comp : OptionalShowOnlyComps)
				{
					if (IsValid(Comp) && Comp->IsRegistered())
					{
						ShowIds.Add(Comp->GetPrimitiveSceneId());
					}
				}
				if (ShowIds.Num() > 0)
				{
					ViewInitOptions.ShowOnlyPrimitives = MoveTemp(ShowIds);
				}
			}

			FSceneView* NewView = new FSceneView(ViewInitOptions);
			ViewFamily.Views.Add(NewView);
			NewView->StartFinalPostprocessSettings(ViewInitOptions.ViewOrigin);
			NewView->EndFinalPostprocessSettings(ViewInitOptions);

			FCanvas Canvas(RTRes, nullptr, World, World->GetFeatureLevel(), FCanvas::CDM_DeferDrawing);
			GetRendererModule().BeginRenderingViewFamily(&Canvas, &ViewFamily);
		}
		return true;
	}

	bool CaptureFullDetailShowcaseScreenshot(
		UWorld* World,
		const FString& OutputPngPath,
		FVector CameraLocation,
		FRotator CameraRotation,
		float FovDegrees,
		int32 Width,
		int32 Height,
		int32 WarmupFrames,
		float ExposureBias)
	{
		if (!World || !World->Scene || OutputPngPath.IsEmpty() || GUsingNullRHI || GDynamicRHI == nullptr || !FApp::CanEverRender())
		{
			return false;
		}

		const int32 ClampedW = FMath::Clamp(Width, 256, 7680);
		const int32 ClampedH = FMath::Clamp(Height, 256, 4320);
		const int32 ClampedWarmup = FMath::Clamp(WarmupFrames, 2, 64);
		const float ClampedFov = FMath::Clamp(FovDegrees, 8.0f, 120.0f);

		FScopedIntCVarOverrides ScopedSyncPSOGuard(/*bInFlushBeforeAndAfter=*/true);
		ScopedSyncPSOGuard.OverrideInt(TEXT("r.AsyncPipelineCompile"), 0);
		ScopedSyncPSOGuard.OverrideInt(TEXT("r.RayTracing.NonBlockingPipelineCreation"), 0);
		ScopedSyncPSOGuard.OverrideInt(TEXT("r.PSOPrecaching"), 0);
		ScopedSyncPSOGuard.OverrideInt(TEXT("r.RDG.ParallelExecute"), 0);
		ScopedSyncPSOGuard.OverrideInt(TEXT("r.MeshDrawCommands.ParallelPassSetup"), 0);
		ScopedSyncPSOGuard.OverrideInt(TEXT("r.MeshDrawCommands.AllowOnDemandShaderCreation"), 0);
		ScopedSyncPSOGuard.OverrideInt(TEXT("r.vt.FeedbackLatency"), 1);
		ScopedSyncPSOGuard.OverrideInt(TEXT("r.VT.AsyncPageRequestTask"), 0);
		ScopedSyncPSOGuard.OverrideInt(TEXT("r.Streaming.FullyLoadUsedTextures"), 1);

		bool bSceneHasVirtualTextures = false;
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			if (AActor* Act = *It)
			{
				TInlineComponentArray<UPrimitiveComponent*> Prims(Act);
				for (UPrimitiveComponent* Prim : Prims)
				{
					if (!Prim || !Prim->IsRegistered() || !Prim->IsVisible()) continue;
					TArray<UMaterialInterface*> UsedMats;
					Prim->GetUsedMaterials(UsedMats, false);
					for (UMaterialInterface* Mat : UsedMats)
					{
						if (!Mat) continue;
						TArray<UTexture*> UsedTex;
						Mat->GetUsedTextures(UsedTex);
						for (UTexture* Tex : UsedTex)
						{
							if (Tex && Tex->VirtualTextureStreaming)
							{
								bSceneHasVirtualTextures = true;
								break;
							}
						}
						if (bSceneHasVirtualTextures) break;
					}
					if (bSceneHasVirtualTextures) break;
				}
			}
			if (bSceneHasVirtualTextures) break;
		}

		FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
		FAssetCompilingManager::Get().FinishAllCompilation();
		FTextureCompilingManager::Get().FinishAllCompilation();
		IStreamingManager::Get().StreamAllResources(2.0f);
		FlushRenderingCommands();
		if (!World->IsGameWorld() || World->IsPaused())
		{
			++GFrameCounter;
			if (World->Scene) World->Scene->IncrementFrameNumber();
		}
		// Always bump bone/cloth motion-vector revision on visible skinned components (including PIE/GameWorld)
		// so FGPUSkinCache::PositionTracker does not cache-hit stale static-pose Chaos Cloth positions!
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			if (AActor* Act = *It)
			{
				TInlineComponentArray<USkinnedMeshComponent*> SkinnedComps(Act);
				for (USkinnedMeshComponent* Skinned : SkinnedComps)
				{
					if (Skinned && Skinned->IsRegistered() && Skinned->IsVisible())
					{
						if (USkinnedMeshComponent* Leader = Skinned->LeaderPoseComponent.Get())
						{
							Leader->RefreshFollowerComponents();
							Leader->ClearMotionVector();
						}
						Skinned->ClearMotionVector();
						Skinned->MarkRenderDynamicDataDirty();
					}
				}
			}
		}
		World->SendAllEndOfFrameUpdates();
		ENQUEUE_RENDER_COMMAND(ADOFlushPreCaptureUniformExpressions)(
			[](FRHICommandListImmediate& RHICmdList)
			{
				FMaterialRenderProxy::UpdateDeferredCachedUniformExpressions(RHICmdList);
			});
		FlushRenderingCommands();
		FAssetCompilingManager::Get().FinishAllCompilation();
		PipelineStateCache::WaitForAllTasks();
		FlushRenderingCommands();

		TStrongObjectPtr<UTextureRenderTarget2D> HdrTarget(NewObject<UTextureRenderTarget2D>(GetTransientPackage(), NAME_None, RF_Transient));
		HdrTarget->RenderTargetFormat = ETextureRenderTargetFormat::RTF_RGBA16f;
		HdrTarget->ClearColor = FLinearColor::Black;
		HdrTarget->bAutoGenerateMips = false;
		HdrTarget->InitAutoFormat(ClampedW, ClampedH);
		HdrTarget->UpdateResourceImmediate(true);

		TStrongObjectPtr<USceneCaptureComponent2D> CaptureComp(NewObject<USceneCaptureComponent2D>(World, NAME_None, RF_Transient));
		CaptureComp->ProjectionType = ECameraProjectionMode::Perspective;
		CaptureComp->FOVAngle = ClampedFov;
		CaptureComp->CaptureSource = ESceneCaptureSource::SCS_FinalToneCurveHDR;
		CaptureComp->bCaptureEveryFrame = false;
		CaptureComp->bCaptureOnMovement = false;
		CaptureComp->bAlwaysPersistRenderingState = true;
		CaptureComp->bOverrideVirtualTextureThrottle = true;
		CaptureComp->bUseRayTracingIfEnabled = true;
		CaptureComp->LODDistanceFactor = 0.18f;
		CaptureComp->MaxViewDistanceOverride = -1.0f;
		CaptureComp->TextureTarget = HdrTarget.Get();

		CaptureComp->ShowFlags.SetTemporalAA(true);
		CaptureComp->ShowFlags.SetAntiAliasing(true);
		CaptureComp->ShowFlags.SetLumenGlobalIllumination(true);
		CaptureComp->ShowFlags.SetLumenReflections(true);
		CaptureComp->ShowFlags.SetAmbientOcclusion(true);
		CaptureComp->ShowFlags.SetContactShadows(true);
		CaptureComp->ShowFlags.SetSubsurfaceScattering(true);
		CaptureComp->ShowFlags.SetDynamicShadows(true);
		CaptureComp->ShowFlags.SetSpecular(true);
		CaptureComp->ShowFlags.SetReflectionEnvironment(true);
		CaptureComp->ShowFlags.SetSkyLighting(true);
		CaptureComp->ShowFlags.SetToneCurve(true);
		CaptureComp->ShowFlags.SetEyeAdaptation(true);
		CaptureComp->ShowFlags.SetBloom(true);
		CaptureComp->ShowFlags.SetHair(true);
		CaptureComp->ShowFlags.SetMotionBlur(false);

		CaptureComp->PostProcessBlendWeight = 1.0f;
		FPostProcessSettings& PP = CaptureComp->PostProcessSettings;
		PP.bOverride_DynamicGlobalIlluminationMethod = true;
		PP.DynamicGlobalIlluminationMethod = EDynamicGlobalIlluminationMethod::Lumen;
		PP.bOverride_ReflectionMethod = true;
		PP.ReflectionMethod = EReflectionMethod::Lumen;
		PP.bOverride_LumenSurfaceCacheResolution = true;
		PP.LumenSurfaceCacheResolution = 1.0f;
		PP.bOverride_AutoExposureMethod = true;
		PP.AutoExposureMethod = EAutoExposureMethod::AEM_Basic;
		// UE 5.9 PostProcessEyeAdaptation.cpp:661-670: when r.DefaultFeature.AutoExposure.ExtendDefaultLuminanceRange != 0
		// (default in UE5 templates), Min/MaxBrightness are EV100 (0.0 = neutral 1.0x luminance, whereas 1.0 = 1 f-stop darker!).
		const IConsoleVariable* ExtendLumCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.DefaultFeature.AutoExposure.ExtendDefaultLuminanceRange"));
		const float NeutralExposureLock = (ExtendLumCVar && ExtendLumCVar->GetInt() != 0) ? 0.0f : 1.0f;
		PP.bOverride_AutoExposureMinBrightness = true;
		PP.AutoExposureMinBrightness = NeutralExposureLock;
		PP.bOverride_AutoExposureMaxBrightness = true;
		PP.AutoExposureMaxBrightness = NeutralExposureLock;
		PP.bOverride_AutoExposureBias = true;
		PP.AutoExposureBias = ExposureBias;
		PP.bOverride_MotionBlurAmount = true;
		PP.MotionBlurAmount = 0.0f;

		CaptureComp->RegisterComponentWithWorld(World);
		CaptureComp->SetWorldLocationAndRotation(CameraLocation, CameraRotation);

		// If the world contains any visible registered UGroomComponent (including subclasses & actorless components),
		// dispatch ONE lightweight non-SceneCapture primary pass so UE 5.9 runs ProcessGuideInterpolation (updating
		// Guides.DeformedRootResource for RBF-bound simulated grooms) before SceneCapture2D renders.
		// DispatchOffscreenPrimaryViewForHairAndParticles enforces a fail-closed world-wide zero-RBF RDG crash guard.
		if (!IsRunningCommandlet())
		{
			bool bHasAnyVisibleGroom = false;
			if (const UClass* NativeGroomCls = FindFirstObject<UClass>(TEXT("GroomComponent"), EFindFirstObjectOptions::NativeFirst))
			{
				ForEachObjectOfClass(NativeGroomCls, [&](UObject* Obj)
				{
					if (bHasAnyVisibleGroom) return;
					UPrimitiveComponent* Prim = Cast<UPrimitiveComponent>(Obj);
					if (!IsValid(Prim) || Prim->IsTemplate() || !Prim->IsRegistered() || Prim->GetWorld() != World || !Prim->IsVisible()) return;
					if (AActor* Act = Prim->GetOwner())
					{
						if (Act->IsHidden()) return;
#if WITH_EDITOR
						if (Act->IsHiddenEd()) return;
#endif
					}
					bHasAnyVisibleGroom = true;
				}, /*bIncludeDerivedClasses=*/true);
			}
			if (bHasAnyVisibleGroom)
			{
				TArray<UPrimitiveComponent*> EmptyShowOnly;
				DispatchOffscreenPrimaryViewForHairAndParticles(World, EmptyShowOnly, CameraLocation, CameraRotation, ClampedFov);
			}
		}

		const float HalfFovRad = FMath::DegreesToRadians(FMath::Clamp(ClampedFov * 0.5f, 2.0f, 85.0f));
		const float FovScreenSize = static_cast<float>(ClampedW) / FMath::Max(FMath::Tan(HalfFovRad), 0.05f);
		IStreamingManager::Get().AddViewInformation(CameraLocation, static_cast<float>(ClampedW), FovScreenSize, 1.0f, /*bOverrideLocation=*/true);
		IStreamingManager::Get().Tick(0.033f);
		IStreamingManager::Get().StreamAllResources(5.0f);
		IStreamingManager::Get().BlockTillAllRequestsFinished(5.0f, false);

		const int32 MinWarmup = bSceneHasVirtualTextures ? FMath::Max(ClampedWarmup, 20) : FMath::Min(ClampedWarmup, 6);
		const int32 MaxWarmup = bSceneHasVirtualTextures ? FMath::Max(ClampedWarmup * 2, 48) : FMath::Max(ClampedWarmup, 14);
		TArray<float> PrevSampledLums;
		float PrevSharpness = -1.0f;
		int32 StableConsecutiveChecks = 0;
		int32 ExecutedFrames = 0;
		int32 LastReadbackFrame = 0;

		const FReadSurfaceDataFlags RawFloatFlags(RCM_MinMax, CubeFace_MAX);
		TArray<FLinearColor> HdrLinearPixels;

		for (int32 Frame = 0; Frame < MaxWarmup; ++Frame)
		{
			ExecutedFrames = Frame + 1;
			if (!World->IsGameWorld() || World->IsPaused())
			{
				++GFrameCounter;
				if (World->Scene) World->Scene->IncrementFrameNumber();
			}
			FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
			FAssetCompilingManager::Get().FinishAllCompilation();
			FTextureCompilingManager::Get().FinishAllCompilation();
			IStreamingManager::Get().AddViewInformation(CameraLocation, static_cast<float>(ClampedW), FovScreenSize, 1.0f, /*bOverrideLocation=*/true);
			IStreamingManager::Get().Tick(0.020f);
			if (bSceneHasVirtualTextures)
			{
				FPlatformProcess::Sleep(0.018f);
			}

			World->SendAllEndOfFrameUpdates();
			ENQUEUE_RENDER_COMMAND(ADOFlushLoopUniformExpressions)(
				[](FRHICommandListImmediate& RHICmdList)
				{
					FMaterialRenderProxy::UpdateDeferredCachedUniformExpressions(RHICmdList);
				});
			FlushRenderingCommands();
			CaptureComp->CaptureScene();
			FlushRenderingCommands();
			PipelineStateCache::WaitForAllTasks();

			const bool bCheckConvergence = (ExecutedFrames >= MinWarmup && (ExecutedFrames % 2 == 0)) || (ExecutedFrames == MinWarmup - 2);
			if (bCheckConvergence)
			{
				if (FTextureRenderTargetResource* RTRes = HdrTarget->GameThread_GetRenderTargetResource())
				{
					if (RTRes->ReadLinearColorPixels(HdrLinearPixels, RawFloatFlags) && HdrLinearPixels.Num() == ClampedW * ClampedH)
					{
						LastReadbackFrame = ExecutedFrames;
						const int32 Stride = 4;
						const int32 SampleW = ClampedW / Stride;
						const int32 SampleH = ClampedH / Stride;
						TArray<float> CurLums;
						CurLums.SetNumUninitialized(SampleW * SampleH);
						double MeanLum = 0.0;
						for (int32 sy = 0; sy < SampleH; ++sy)
						{
							for (int32 sx = 0; sx < SampleW; ++sx)
							{
								const float L = LinearLuminance(HdrLinearPixels[(sy * Stride) * ClampedW + (sx * Stride)]);
								CurLums[sy * SampleW + sx] = L;
								MeanLum += L;
							}
						}
						MeanLum /= FMath::Max(static_cast<double>(CurLums.Num()), 1.0);

						double LapSum = 0.0;
						int32 LapCount = 0;
						for (int32 sy = 1; sy < SampleH - 1; ++sy)
						{
							for (int32 sx = 1; sx < SampleW - 1; ++sx)
							{
								const float C = CurLums[sy * SampleW + sx];
								if (C < 0.005f) continue;
								const float Lap = FMath::Abs(
									4.0f * C
									- CurLums[sy * SampleW + (sx - 1)]
									- CurLums[sy * SampleW + (sx + 1)]
									- CurLums[(sy - 1) * SampleW + sx]
									- CurLums[(sy + 1) * SampleW + sx]);
								LapSum += Lap;
								++LapCount;
							}
						}
						const float CurSharpness = (LapCount > 0) ? static_cast<float>(LapSum / static_cast<double>(LapCount)) : 0.0f;

						float RelRmsDelta = 1.0f;
						if (PrevSampledLums.Num() == CurLums.Num())
						{
							double SqDiff = 0.0;
							for (int32 i = 0; i < CurLums.Num(); ++i)
							{
								const double D = static_cast<double>(CurLums[i] - PrevSampledLums[i]);
								SqDiff += D * D;
							}
							RelRmsDelta = static_cast<float>(FMath::Sqrt(SqDiff / FMath::Max(static_cast<double>(CurLums.Num()), 1.0)) / FMath::Max(MeanLum, 0.02));
						}

						const float SharpGain = (PrevSharpness > 1.0e-5f) ? ((CurSharpness - PrevSharpness) / PrevSharpness) : 0.0f;
						PrevSampledLums = MoveTemp(CurLums);
						PrevSharpness = CurSharpness;

						const float RmsThresh = bSceneHasVirtualTextures ? 0.0025f : 0.0015f;
						const float SharpThresh = bSceneHasVirtualTextures ? 0.0050f : 0.0020f;
						if (ExecutedFrames >= MinWarmup && RelRmsDelta <= RmsThresh && SharpGain <= SharpThresh)
						{
							++StableConsecutiveChecks;
							if (StableConsecutiveChecks >= 2)
							{
								break;
							}
						}
						else
						{
							StableConsecutiveChecks = 0;
						}
					}
				}
			}
		}

		bool bSaved = false;
		{
			float StreamPoolMb = 0.0f;
			float StreamReqMb = 0.0f;
			float StreamOverMb = 0.0f;
			QueryTextureStreamingPoolStatsMb(StreamPoolMb, StreamReqMb, StreamOverMb);
			if (StreamOverMb > 0.5f)
			{
				UE_LOG(
					LogTemp,
					Warning,
					TEXT("[AgentDataOptics] CaptureFullDetailShowcaseScreenshot: Texture Streaming Pool is OVER BUDGET by %.1f MB (required %.1f MB / pool %.1f MB) -- non-VT textures may render at blurry low mips."),
					StreamOverMb,
					StreamReqMb,
					StreamPoolMb);
			}
		}
		if (FTextureRenderTargetResource* RTRes = HdrTarget->GameThread_GetRenderTargetResource())
		{
			if (LastReadbackFrame != ExecutedFrames || HdrLinearPixels.Num() != ClampedW * ClampedH)
			{
				RTRes->ReadLinearColorPixels(HdrLinearPixels, RawFloatFlags);
			}
			if (HdrLinearPixels.Num() == ClampedW * ClampedH)
			{
				TArray<FColor> SrgbPixels;
				SrgbPixels.SetNumUninitialized(ClampedW * ClampedH);
				for (int32 i = 0; i < HdrLinearPixels.Num(); ++i)
				{
					FColor C = HdrLinearPixels[i].ToFColor(/*bSRGB=*/true);
					C.A = 255;
					SrgbPixels[i] = C;
				}
				bSaved = SaveColorBufferToPng(FPaths::ConvertRelativePathToFull(OutputPngPath), ClampedW, ClampedH, SrgbPixels);
			}
		}

		CaptureComp->TextureTarget = nullptr;
		CaptureComp->DestroyComponent();
		HdrTarget->ReleaseResource();
		FlushRenderingCommands();

		return bSaved;
	}
}

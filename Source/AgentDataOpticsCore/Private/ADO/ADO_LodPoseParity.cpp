// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ Skeletal LOD Pose Parity & MetaHuman Breast/Pectoral LOD AutoFix implementation (ZERO UHT macros).

#include "ADO/ADO_LodPoseParity.h"

#if ADO_WITH_LOD_POSE_PARITY

#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_RhiGuards.h"
#include "ADO/ADO_SkinCache.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimSequenceBase.h"
#include "Animation/AnimSingleNodeInstance.h"
#include "Animation/MorphTarget.h"
#include "AnimationRuntime.h"
#include "BoneWeights.h"
#include "Components/LODSyncComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkeletalMeshLODSettings.h"
#include "GameFramework/Actor.h"
#include "LODSyncInterface.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "MeshDescription.h"
#include "Misc/App.h"
#include "Misc/PackageName.h"
#include "Misc/ScopeExit.h"
#include "RHI.h"
#include "Rendering/SkeletalMeshModel.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "RenderingThread.h"
#include "SkeletalMeshAttributes.h"
#include "StaticMeshAttributes.h"
#include "UObject/Package.h"
#include "UObject/UnrealType.h"
#if WITH_EDITOR
#include "SkinnedAssetCompiler.h"
#include "UObject/SavePackage.h"
#include "UObject/UObjectIterator.h"
#endif

namespace ADO_NS
{
	namespace LodParityDetail
	{
		struct FSkeletalMeshProtectedAccessor : public USkeletalMeshComponent
		{
			void RestoreAnimationModeSilently(EAnimationMode::Type InOrigAnimMode)
			{
				// Direct protected AnimationMode assignment avoids SetAnimationMode() -> InitializeAnimScriptInstance(true),
				// which in UE 5.9 (SkeletalMeshComponent.cpp:1371, 5243) still spawns PostProcessAnimInstance, fires BeginPlay,
				// and broadcasts OnAnimInitialized even when bDisablePostProcessBlueprint == true.
				AnimationMode = InOrigAnimMode;
				ClearAnimScriptInstance();
			}
		};

		// Zero-data-member protected accessors for UE 5.9 USkinnedMeshComponent & USkeletalMeshLODSettings internals
		struct FSkinnedMeshProtectedAccessor : public USkinnedMeshComponent
		{
			static bool ReadAreBoneTransformsValid(const USkinnedMeshComponent* Comp)
			{
				return Comp != nullptr && static_cast<const FSkinnedMeshProtectedAccessor*>(Comp)->AreBoneTransformsValid();
			}

			void SnapshotBoneTransformValidity(TBitArray<>& OutValidMask, bool& bOutMaskUpToDate, bool& bOutHasValid) const
			{
				OutValidMask = GetValidMeshPoseTransforms();
				bOutMaskUpToDate = (bValidMeshPoseTransformsUpToDate != 0);
				bOutHasValid = (bHasValidBoneTransform != 0);
			}

			void RestoreBoneTransformValidity(const TBitArray<>& InValidMask, bool bInMaskUpToDate, bool bInHasValid)
			{
				GetMutableValidMeshPoseTransforms() = InValidMask;
				bValidMeshPoseTransformsUpToDate = bInMaskUpToDate ? 1 : 0;
				bHasValidBoneTransform = bInHasValid ? 1 : 0;
			}

#if !WITH_EDITOR
			void ApplySavedComponentSpaceTransformsNonEditor(
				const TArray<FTransform>& SavedCS,
				const TBitArray<>& InValidMask,
				bool bInMaskUpToDate,
				bool bInHasValid)
			{
				if (!LeaderPoseComponent.IsValid() && SavedCS.Num() > 0 && GetEditableComponentSpaceTransforms().Num() == SavedCS.Num())
				{
					GetEditableComponentSpaceTransforms() = SavedCS;
					bNeedToFlipSpaceBaseBuffers = true;
					bHasValidBoneTransform = false;
					FlipEditableSpaceBases();
				}
				RestoreBoneTransformValidity(InValidMask, bInMaskUpToDate, bInHasValid);
				InvalidateCachedBounds();
				UpdateBounds();
				MarkRenderTransformDirty();
				MarkRenderDynamicDataDirty();
			}
#endif
		};

#if WITH_EDITOR
		struct FSkeletalMeshLODSettingsProtectedAccessor : public USkeletalMeshLODSettings
		{
			void PopulateFromMeshSafe(USkeletalMesh* InMesh)
			{
				if (!InMesh) return;
				const int32 NumSettings = InMesh->GetLODNum();
				const FSkeletalMeshModel* ImportedModel = InMesh->GetImportedModel();
				if (ImportedModel != nullptr && ImportedModel->LODModels.Num() >= NumSettings)
				{
					SetLODSettingsFromMesh(InMesh);
					return;
				}

				// Safe mirror of UE 5.9 USkeletalMeshLODSettings::SetLODSettingsFromMesh (SkeletalMeshLODSettings.cpp:240-310)
				// guarding against null ImportedModel or LODModels.Num() < GetLODNum() on transient/runtime/partially-imported meshes.
				MinLod = InMesh->GetMinLod();
				MinQualityLevelLod = InMesh->GetQualityLevelMinLod();
				DisableBelowMinLodStripping = InMesh->GetDisableBelowMinLodStripping();
				NoRefStreamingLODBias = InMesh->GetNoRefStreamingLODBias();
#if WITH_EDITORONLY_DATA
				bOverrideLODStreamingSettings = InMesh->GetOverrideLODStreamingSettings();
				bSupportLODStreaming = InMesh->GetSupportLODStreaming();
				MaxNumStreamedLODs = InMesh->GetMaxNumStreamedLODs();
				MaxNumOptionalLODs = InMesh->GetMaxNumOptionalLODs();
#endif
				LODGroups.Reset(NumSettings);
				LODGroups.AddDefaulted(NumSettings);

				for (int32 Index = 0; Index < NumSettings; ++Index)
				{
					const FSkeletalMeshLODInfo* LODInfo = InMesh->GetLODInfo(Index);
					if (!LODInfo) continue;
					FSkeletalMeshLODGroupSettings& Setting = LODGroups[Index];
					Setting.ReductionSettings = LODInfo->ReductionSettings;
					Setting.ScreenSize = LODInfo->ScreenSize;
					Setting.LODHysteresis = LODInfo->LODHysteresis;

					Setting.BonesToPrioritize.Reset();
					for (const FBoneReference& Bone : LODInfo->BonesToPrioritize)
					{
						Setting.BonesToPrioritize.Add(Bone.BoneName);
					}

					const FSkeletalMeshLODModel* LodModel = (ImportedModel && ImportedModel->LODModels.IsValidIndex(Index))
						? &ImportedModel->LODModels[Index]
						: nullptr;
					Setting.SectionsToPrioritize.Reset();
					for (const FSectionReference& SectionReference : LODInfo->SectionsToPrioritize)
					{
						int32 FinalSettingSectionIndex = SectionReference.SectionIndex;
						if (LodModel && !SectionReference.IsValidToEvaluate(*LodModel))
						{
							FinalSettingSectionIndex = INDEX_NONE;
						}
						if (FinalSettingSectionIndex != INDEX_NONE)
						{
							Setting.SectionsToPrioritize.AddUnique(FinalSettingSectionIndex);
						}
					}

					Setting.WeightOfPrioritization = LODInfo->WeightOfPrioritization;
					Setting.BakePose = LODInfo->BakePose;
					Setting.BoneFilterActionOption = EBoneFilterActionOption::Remove;
					Setting.BoneList.Reset();
					for (int32 BoneIndex = 0; BoneIndex < LODInfo->BonesToRemove.Num(); ++BoneIndex)
					{
						FBoneFilter NewFilter;
						NewFilter.bExcludeSelf = false;
						NewFilter.BoneName = LODInfo->BonesToRemove[BoneIndex].BoneName;
						Setting.BoneList.Add(NewFilter);
					}
					Setting.bAllowMeshDeformer = LODInfo->bAllowMeshDeformer;
				}
			}
		};
#endif // WITH_EDITOR

		static bool IsPectoralBoneName(const FName BoneName)
		{
			const FString Lower = BoneName.ToString().ToLower();
			return Lower.Contains(TEXT("clavicle_pec")) || Lower.Contains(TEXT("breast")) || Lower.Contains(TEXT("pec_"));
		}

#if WITH_EDITOR
		static bool CanMutateAssetInMemory(const UObject* Asset)
		{
			if (!Asset) return false;
			const UPackage* Pkg = Asset->GetOutermost();
			if (!Pkg) return false;
			if (Pkg == GetTransientPackage()) return true;
			const FString PkgName = Pkg->GetName();
			return PkgName.StartsWith(TEXT("/Game/")) || PkgName.StartsWith(TEXT("/Temp/"));
		}

		static bool CanSaveAssetToDisk(const UObject* Asset)
		{
			if (!Asset || !Asset->IsAsset()) return false;
			const UPackage* Pkg = Asset->GetOutermost();
			if (!Pkg || Pkg == GetTransientPackage() || Asset->GetOuter() != Pkg || Pkg->ContainsMap()) return false;
			return Pkg->GetName().StartsWith(TEXT("/Game/"));
		}

		static bool SaveAssetPackage(UObject* Asset)
		{
			if (!CanSaveAssetToDisk(Asset)) return false;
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
#endif // WITH_EDITOR

		static int32 GetRawForcedLodModel(const USkinnedMeshComponent* Comp)
		{
			if (!Comp) return 0;
			PRAGMA_DISABLE_DEPRECATION_WARNINGS
			return Comp->ForcedLodModel;
			PRAGMA_ENABLE_DEPRECATION_WARNINGS
		}

#if WITH_EDITOR
		struct FExternalMorphTargetBackup
		{
			FName Name;
			TWeakObjectPtr<UMorphTarget> OrigObject;
			TArray<FMorphTargetLODModel> LodModels;
			TArray<uint32> PreLodBaseVertCounts;
		};

		static void SnapshotExternalMorphTargets(USkeletalMesh* Mesh, TArray<FExternalMorphTargetBackup>& OutBackups)
		{
			OutBackups.Reset();
			if (!Mesh) return;
			const FSkeletalMeshRenderData* PreRD = Mesh->GetResourceForRendering();
			for (UMorphTarget* MT : Mesh->GetMorphTargets())
			{
				if (!IsValid(MT) || !MT->HasValidData()) continue;
				FExternalMorphTargetBackup B;
				B.Name = MT->GetFName();
				B.OrigObject = MT;
				B.LodModels = MT->GetMorphLODModels();
				B.PreLodBaseVertCounts.SetNumZeroed(B.LodModels.Num());
				for (int32 LodIdx = 0; LodIdx < B.LodModels.Num(); ++LodIdx)
				{
					const int32 DeclaredBaseVerts = B.LodModels[LodIdx].NumBaseMeshVerts;
					if (DeclaredBaseVerts > 0)
					{
						B.PreLodBaseVertCounts[LodIdx] = static_cast<uint32>(DeclaredBaseVerts);
					}
					else if (PreRD && PreRD->LODRenderData.IsValidIndex(LodIdx))
					{
						B.PreLodBaseVertCounts[LodIdx] = PreRD->LODRenderData[LodIdx].GetNumVertices();
					}
				}
				OutBackups.Add(MoveTemp(B));
			}
		}

		static void RestoreMissingExternalMorphTargets(USkeletalMesh* Mesh, const TArray<FExternalMorphTargetBackup>& Backups)
		{
			if (!Mesh || Backups.IsEmpty()) return;
			const FSkeletalMeshRenderData* PostRD = Mesh->GetResourceForRendering();
			bool bRestoredAny = false;
			for (const FExternalMorphTargetBackup& Backup : Backups)
			{
				if (Mesh->FindMorphTarget(Backup.Name) != nullptr)
				{
					continue;
				}
				TArray<FMorphTargetLODModel> ValidatedLods = Backup.LodModels;
				bool bHasValidLodData = false;
				for (int32 LodIdx = 0; LodIdx < ValidatedLods.Num(); ++LodIdx)
				{
					FMorphTargetLODModel& ML = ValidatedLods[LodIdx];
					if (PostRD && PostRD->LODRenderData.IsValidIndex(LodIdx))
					{
						const FSkeletalMeshLODRenderData& PostLodRD = PostRD->LODRenderData[LodIdx];
						const uint32 NumLodVerts = PostLodRD.GetNumVertices();
						const uint32 ExpectedBaseVerts = Backup.PreLodBaseVertCounts.IsValidIndex(LodIdx)
							? Backup.PreLodBaseVertCounts[LodIdx]
							: 0u;
						bool bTopologyCompatible = (NumLodVerts > 0) && (ExpectedBaseVerts == 0u || ExpectedBaseVerts == NumLodVerts);
						if (bTopologyCompatible)
						{
							for (const FMorphTargetDelta& Delta : ML.Vertices)
							{
								if (Delta.SourceIdx >= NumLodVerts)
								{
									bTopologyCompatible = false;
									break;
								}
							}
						}
						if (!bTopologyCompatible)
						{
							ML.Reset();
						}
						else if (ML.Vertices.Num() > 0)
						{
							ML.NumBaseMeshVerts = static_cast<int32>(NumLodVerts);
							ML.NumVertices = ML.Vertices.Num();
							ML.SectionIndices.Reset();
							for (const FMorphTargetDelta& Delta : ML.Vertices)
							{
								for (int32 SecIdx = 0; SecIdx < PostLodRD.RenderSections.Num(); ++SecIdx)
								{
									const FSkelMeshRenderSection& Sec = PostLodRD.RenderSections[SecIdx];
									if (Delta.SourceIdx >= Sec.BaseVertexIndex &&
										Delta.SourceIdx < Sec.BaseVertexIndex + Sec.NumVertices)
									{
										ML.SectionIndices.AddUnique(SecIdx);
										break;
									}
								}
							}
							bHasValidLodData = true;
						}
					}
					else if (ML.Vertices.Num() > 0)
					{
						ML.NumVertices = ML.Vertices.Num();
						bHasValidLodData = true;
					}
				}
				if (!bHasValidLodData)
				{
					continue;
				}
				UMorphTarget* TargetMT = nullptr;
				if (UMorphTarget* Reused = Backup.OrigObject.Get(/*bEvenIfPendingKill=*/true))
				{
					if (!Reused->HasAnyFlags(RF_BeginDestroyed | RF_FinishDestroyed) &&
						Reused->GetOuter() == Mesh &&
						Reused->GetFName() == Backup.Name)
					{
						Reused->ClearGarbage();
						Reused->ClearInternalFlags(EInternalObjectFlags::Async);
						TargetMT = Reused;
					}
				}
				if (!TargetMT)
				{
					TargetMT = NewObject<UMorphTarget>(Mesh, Backup.Name);
				}
				if (TargetMT)
				{
					TargetMT->BaseSkelMesh = Mesh;
					TargetMT->GetMorphLODModels() = MoveTemp(ValidatedLods);
					Mesh->RegisterMorphTarget(TargetMT, /*bInvalidateRenderData=*/false);
					bRestoredAny = true;
				}
			}
			if (bRestoredAny)
			{
				Mesh->InitMorphTargets(/*bInKeepEmptyMorphTargets=*/false);
				if (FApp::CanEverRender())
				{
					FSkeletalMeshRenderData* RD = Mesh->GetResourceForRendering();
					if (RD && RD->IsInitialized())
					{
						FSkinnedMeshComponentRecreateRenderStateContext RecreateCtx(Mesh);
						Mesh->ReleaseResources();
						Mesh->ReleaseResourcesFence.Wait();
						struct FMorphVertexInfoBuffersAccessor : public FMorphTargetVertexInfoBuffers
						{
							void ResetCpuDataPublic() { ResetCPUData(); }
						};
						for (FSkeletalMeshLODRenderData& LodRD : RD->LODRenderData)
						{
							static_cast<FMorphVertexInfoBuffersAccessor*>(&LodRD.MorphTargetVertexInfoBuffers)->ResetCpuDataPublic();
						}
						Mesh->InitResources();
					}
				}
				TArray<TWeakObjectPtr<USkeletalMeshComponent>> AffectedComps;
				for (TObjectIterator<USkeletalMeshComponent> It; It; ++It)
				{
					if (IsValid(*It) && !It->IsTemplate() && It->GetSkeletalMeshAsset() == Mesh)
					{
						AffectedComps.Add(*It);
					}
				}
				// Discover all leader/follower components connected to AffectedComps (expanding BOTH upward via
				// LeaderPoseComponent and downward via GetFollowerPoseComponents so even unregistered/desynced
				// links are captured), then sort by ascending LeaderPose chain depth so:
				//   Pass 1 (reverse = deepest leaves first): drains follower parallel tasks BEFORE any ancestor completes.
				//   Pass 2 (forward = roots first): repairs roots on Mesh, then pushes UpdateFollowerComponent()
				//          strictly parent-before-child down all follower chains.
				TArray<USkinnedMeshComponent*> DiscoveredNodes;
				TSet<const USkinnedMeshComponent*> VisitedNodes;
				for (const TWeakObjectPtr<USkeletalMeshComponent>& WeakComp : AffectedComps)
				{
					if (USkinnedMeshComponent* Seed = WeakComp.Get(); IsValid(Seed) && !VisitedNodes.Contains(Seed))
					{
						VisitedNodes.Add(Seed);
						DiscoveredNodes.Add(Seed);
					}
				}
				for (int32 qi = 0; qi < DiscoveredNodes.Num(); ++qi)
				{
					USkinnedMeshComponent* Cur = DiscoveredNodes[qi];
					if (!IsValid(Cur)) continue;
					if (USkinnedMeshComponent* Leader = Cur->LeaderPoseComponent.Get(); IsValid(Leader) && !VisitedNodes.Contains(Leader))
					{
						VisitedNodes.Add(Leader);
						DiscoveredNodes.Add(Leader);
					}
					for (const TWeakObjectPtr<USkinnedMeshComponent>& WeakChild : Cur->GetFollowerPoseComponents())
					{
						if (USkinnedMeshComponent* Child = WeakChild.Get(); IsValid(Child) && !VisitedNodes.Contains(Child))
						{
							VisitedNodes.Add(Child);
							DiscoveredNodes.Add(Child);
						}
					}
				}
				struct FOrderedMorphNode
				{
					TWeakObjectPtr<USkinnedMeshComponent> Comp;
					int32 Depth = 0;
				};
				TArray<FOrderedMorphNode> OrderedNodes;
				OrderedNodes.Reserve(DiscoveredNodes.Num());
				for (USkinnedMeshComponent* Node : DiscoveredNodes)
				{
					int32 Depth = 0;
					TSet<const USkinnedMeshComponent*> ChainVisited;
					const USkinnedMeshComponent* Walk = Node;
					while (IsValid(Walk) && !ChainVisited.Contains(Walk))
					{
						ChainVisited.Add(Walk);
						const USkinnedMeshComponent* NextLeader = Walk->LeaderPoseComponent.Get();
						if (!IsValid(NextLeader) || ChainVisited.Contains(NextLeader)) break;
						++Depth;
						Walk = NextLeader;
					}
					OrderedNodes.Add({ Node, Depth });
				}
				OrderedNodes.StableSort([](const FOrderedMorphNode& A, const FOrderedMorphNode& B)
				{
					return A.Depth < B.Depth;
				});

				// Pass 1 (Leaves -> Roots): drain all parallel animation evaluation tasks safely.
				for (int32 i = OrderedNodes.Num() - 1; i >= 0; --i)
				{
					if (USkeletalMeshComponent* SkelNode = Cast<USkeletalMeshComponent>(OrderedNodes[i].Comp.Get());
						IsValid(SkelNode) && SkelNode->IsRunningParallelEvaluation())
					{
						SkelNode->HandleExistingParallelEvaluationTask(/*bBlockOnTask=*/true, /*bPerformPostAnimEvaluation=*/true);
					}
				}

				// Pass 2 (Roots -> Leaves): repair roots on Mesh and push updated morphs down follower chains.
				TSet<const USkinnedMeshComponent*> NeedsFollowerPush;
				for (const FOrderedMorphNode& Entry : OrderedNodes)
				{
					USkinnedMeshComponent* Node = Entry.Comp.Get();
					if (!IsValid(Node)) continue;
					USkeletalMeshComponent* SkelNode = Cast<USkeletalMeshComponent>(Node);
					const bool bOnMesh = (SkelNode != nullptr && SkelNode->GetSkeletalMeshAsset() == Mesh);
					const USkinnedMeshComponent* LiveLeader = Node->LeaderPoseComponent.Get();
					if (!IsValid(LiveLeader))
					{
						if (bOnMesh)
						{
							if (!SkelNode->IsRunningParallelEvaluation())
							{
								// Mirror private USkeletalMeshComponent::ResetMorphTargetCurves() (SkeletalMeshComponent.cpp:1994-2008)
								// so MorphTargetWeights.Num() always equals Mesh->GetMorphTargets().Num() (zeroed) even when no curves are active.
								SkelNode->ActiveMorphTargets.Reset();
								SkelNode->MorphTargetWeights.Reset();
								SkelNode->MorphTargetWeights.SetNumZeroed(Mesh->GetMorphTargets().Num());
								if (UAnimInstance* AnimInst = SkelNode->GetAnimInstance())
								{
									AnimInst->RefreshCurves(SkelNode);
									for (UAnimInstance* LinkedInst : static_cast<const USkeletalMeshComponent*>(SkelNode)->GetLinkedAnimInstances())
									{
										if (LinkedInst) LinkedInst->RefreshCurves(SkelNode);
									}
									if (UAnimInstance* PostInst = SkelNode->GetPostProcessInstance())
									{
										PostInst->RefreshCurves(SkelNode);
									}
								}
								if (SkelNode->GetMorphTargetCurves().Num() > 0)
								{
									FAnimationRuntime::AppendActiveMorphTargets(Mesh, SkelNode->GetMorphTargetCurves(), SkelNode->ActiveMorphTargets, SkelNode->MorphTargetWeights);
								}
							}
							SkelNode->MarkRenderDynamicDataDirty();
							NeedsFollowerPush.Add(Node);
						}
					}
					else if (bOnMesh || NeedsFollowerPush.Contains(LiveLeader))
					{
						if (!SkelNode || !SkelNode->IsRunningParallelEvaluation())
						{
							Node->UpdateFollowerComponent();
							NeedsFollowerPush.Add(Node);
						}
					}
				}
			}
		}

		static bool NeutralizeLodAutoReductionIfActive(USkeletalMesh* SkelMesh, int32 LodIdx)
		{
			if (!SkelMesh || LodIdx < 0 || !SkelMesh->IsReductionActive(LodIdx)) return false;
			if (FSkeletalMeshLODInfo* LodInfo = SkelMesh->GetLODInfo(LodIdx))
			{
				LodInfo->bHasBeenSimplified = false;
				LodInfo->ReductionSettings.BaseLOD = LodIdx;
				LodInfo->ReductionSettings.TerminationCriterion = SMTC_NumOfTriangles;
				LodInfo->ReductionSettings.NumOfTrianglesPercentage = 1.0f;
				LodInfo->ReductionSettings.NumOfVertPercentage = 1.0f;
				LodInfo->ReductionSettings.MaxNumOfTriangles = MAX_uint32;
				LodInfo->ReductionSettings.MaxNumOfVerts = MAX_uint32;
#if WITH_EDITORONLY_DATA
				LodInfo->ReductionSettings.MaxNumOfTrianglesPercentage = MAX_uint32;
				LodInfo->ReductionSettings.MaxNumOfVertsPercentage = MAX_uint32;
#endif
				LodInfo->ReductionSettings.MaxDeviationPercentage = 0.0f;
				return true;
			}
			return false;
		}
#endif // WITH_EDITOR

		static int32 CountBoneWeightedVerticesInLod(USkeletalMesh* SkelMesh, int32 LodIdx, int32 BoneIndex)
		{
			if (!SkelMesh || BoneIndex == INDEX_NONE) return 0;

			// Prefer compiled RenderData first (guarded by CPU-accessibility check) because BonesToRemove
			// is applied during build to RenderData/LODModel rather than the source FMeshDescription.
			const FSkeletalMeshRenderData* RenderData = SkelMesh->GetResourceForRendering();
			if (RenderData && RenderData->LODRenderData.IsValidIndex(LodIdx))
			{
				const FSkeletalMeshLODRenderData& LodData = RenderData->LODRenderData[LodIdx];
				const FSkinWeightVertexBuffer& SWVB = LodData.SkinWeightVertexBuffer;
				const uint32 NumVerts = SWVB.GetNumVertices();
				if (NumVerts > 0 && IsSkinWeightsCPUAccessible(&SWVB, NumVerts))
				{
					int32 Count = 0;
					const uint32 MaxInf = SWVB.GetMaxBoneInfluences();
					for (const FSkelMeshRenderSection& Sec : LodData.RenderSections)
					{
						int32 LocalIdx = INDEX_NONE;
						for (int32 i = 0; i < Sec.BoneMap.Num(); ++i)
						{
							if (Sec.BoneMap[i] == static_cast<FBoneIndexType>(BoneIndex))
							{
								LocalIdx = i;
								break;
							}
						}
						if (LocalIdx == INDEX_NONE) continue;

						const uint32 StartV = Sec.BaseVertexIndex;
						const uint32 EndV = FMath::Min<uint32>(NumVerts, StartV + Sec.NumVertices);
						for (uint32 v = StartV; v < EndV; ++v)
						{
							for (uint32 inf = 0; inf < MaxInf; ++inf)
							{
								if (SWVB.GetBoneWeight(v, inf) > 0 && static_cast<int32>(SWVB.GetBoneIndex(v, inf)) == LocalIdx)
								{
									++Count;
									break;
								}
							}
						}
					}
					return Count;
				}
			}

#if WITH_EDITOR
			// Fallback to MeshDescription when RenderData is unavailable or GPU-only.
			if (SkelMesh->HasMeshDescription(LodIdx))
			{
				if (const FMeshDescription* MD = SkelMesh->GetMeshDescription(LodIdx))
				{
					FSkeletalMeshConstAttributes SkelAttrs(*MD);
					FSkinWeightsVertexAttributesConstRef VSW = SkelAttrs.GetVertexSkinWeights();
					if (VSW.IsValid())
					{
						int32 Count = 0;
						for (const FVertexID VID : MD->Vertices().GetElementIDs())
						{
							for (const UE::AnimationCore::FBoneWeight& BW : VSW.Get(VID))
							{
								if (BW.GetBoneIndex() == BoneIndex && BW.GetWeight() > 0.001f)
								{
									++Count;
									break;
								}
							}
						}
						return Count;
					}
				}
			}
#endif // WITH_EDITOR

			return 0;
		}

		static bool IsBoneListedInBonesToRemove(const USkeletalMesh* SkelMesh, int32 LodIdx, FName BoneName)
		{
			if (!SkelMesh) return false;
			const FReferenceSkeleton& RefSkel = SkelMesh->GetRefSkeleton();

			// Collect self + ancestor bone names (removing any ancestor strips all descendants in UE)
			TArray<FName, TInlineAllocator<16>> ChainNames;
			ChainNames.Add(BoneName);
			const int32 TargetBoneIdx = RefSkel.FindBoneIndex(BoneName);
			int32 CurIdx = TargetBoneIdx;
			while (CurIdx != INDEX_NONE)
			{
				const int32 ParentIdx = RefSkel.GetParentIndex(CurIdx);
				if (ParentIdx == INDEX_NONE || ParentIdx == CurIdx) break;
				ChainNames.Add(RefSkel.GetBoneName(ParentIdx));
				CurIdx = ParentIdx;
			}

			const FSkeletalMeshLODInfo* LodInfo = SkelMesh->GetLODInfo(LodIdx);
			if (LodInfo)
			{
				for (const FBoneReference& Ref : LodInfo->BonesToRemove)
				{
					if (ChainNames.Contains(Ref.BoneName))
					{
						return true;
					}
				}
			}
			if (const USkeletalMeshLODSettings* LodSettings = SkelMesh->GetLODSettings())
			{
				if (LodIdx < LodSettings->GetNumberOfSettings())
				{
					const FSkeletalMeshLODGroupSettings& Group = LodSettings->GetSettingsForLODLevel(LodIdx);
					if (Group.BoneFilterActionOption == EBoneFilterActionOption::Remove)
					{
						for (const FBoneFilter& Filter : Group.BoneList)
						{
							if (Filter.BoneName == BoneName && !Filter.bExcludeSelf)
							{
								return true;
							}
							// Removing any ancestor removes all descendants regardless of bExcludeSelf on the ancestor
							for (int32 c = 1; c < ChainNames.Num(); ++c)
							{
								if (Filter.BoneName == ChainNames[c])
								{
									return true;
								}
							}
						}
					}
					else if (Group.BoneFilterActionOption == EBoneFilterActionOption::Keep)
					{
						// Root bone (index 0) is never stripped.
						if (TargetBoneIdx == 0)
						{
							return false;
						}
						// Keep mode: BoneName survives iff directly listed with !bExcludeSelf OR it is an ancestor of a kept Filter.BoneName
						// (matches USkeletalMeshLODSettings::SetLODSettingsToMesh in UE 5.9).
						bool bKept = false;
						for (const FBoneFilter& Filter : Group.BoneList)
						{
							if (Filter.BoneName == BoneName && !Filter.bExcludeSelf)
							{
								bKept = true;
								break;
							}
							// Keeping a descendant (even with bExcludeSelf) keeps its required ancestor chain
							int32 DescIdx = RefSkel.FindBoneIndex(Filter.BoneName);
							int32 Safety = 0;
							while (DescIdx != INDEX_NONE && Safety++ < 1024)
							{
								const int32 PIdx = RefSkel.GetParentIndex(DescIdx);
								if (PIdx == INDEX_NONE || PIdx == DescIdx) break;
								if (RefSkel.GetBoneName(PIdx) == BoneName)
								{
									bKept = true;
									break;
								}
								DescIdx = PIdx;
							}
							if (bKept) break;
						}
						if (!bKept)
						{
							return true;
						}
					}
				}
			}
			return false;
		}
	} // namespace LodParityDetail

	FSkeletalLodPoseParityReport AuditSkeletalMeshLodPoseParity(
		USkeletalMeshComponent* TargetComponent,
		UAnimSequenceBase* OptionalAnimationAsset,
		float SampleTimeSec,
		const TArray<FName>& OptionalBonesToAudit,
		FName ReferenceBoneName,
		float MaxAllowedDriftMm,
		const FString& OptionalDiagnosticStripPngPath,
		int32 Resolution)
	{
		FSkeletalLodPoseParityReport Report;
		Report.bUsedHardwareRhi = (!GUsingNullRHI && GDynamicRHI != nullptr && FApp::CanEverRender());

		if (!TargetComponent || !TargetComponent->GetSkeletalMeshAsset())
		{
			Report.FailureCodes.AddUnique(TEXT("LOD_PARITY_INVALID_COMPONENT"));
			Report.SummaryLog = TEXT("[AgentDataOptics — LodPoseParity] FAIL: TargetComponent or SkeletalMesh asset is null.");
			return Report;
		}

		USkeletalMesh* SkelMesh = TargetComponent->GetSkeletalMeshAsset();
		Report.MeshName = SkelMesh->GetName();
		const FReferenceSkeleton& RefSkel = SkelMesh->GetRefSkeleton();
		Report.NumLods = SkelMesh->GetLODNum();

		if (Report.NumLods <= 1)
		{
			Report.bPassed = true;
			Report.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — LodPoseParity] PASS: %s has only %d LOD."), *Report.MeshName, Report.NumLods);
			return Report;
		}

		// Resolve reference bone (spine_04 -> spine_03 -> pelvis -> bone 0)
		int32 RefBoneIdx = RefSkel.FindBoneIndex(ReferenceBoneName);
		if (RefBoneIdx == INDEX_NONE) RefBoneIdx = RefSkel.FindBoneIndex(FName(TEXT("spine_03")));
		if (RefBoneIdx == INDEX_NONE) RefBoneIdx = RefSkel.FindBoneIndex(FName(TEXT("pelvis")));
		if (RefBoneIdx == INDEX_NONE && RefSkel.GetNum() > 0) RefBoneIdx = 0;
		const FName ResolvedRefBone = (RefBoneIdx != INDEX_NONE) ? RefSkel.GetBoneName(RefBoneIdx) : NAME_None;
		Report.ReferenceBoneName = ResolvedRefBone.ToString();

		// Resolve audited corrective bones
		TArray<FName> AuditBones;
		if (OptionalBonesToAudit.Num() > 0)
		{
			for (const FName& B : OptionalBonesToAudit)
			{
				if (RefSkel.FindBoneIndex(B) != INDEX_NONE)
				{
					AuditBones.AddUnique(B);
				}
			}
		}
		else
		{
			static const TCHAR* DefaultCorrectives[] = {
				TEXT("clavicle_pec_l"),
				TEXT("clavicle_pec_r"),
				TEXT("spine_04_latissimus_l"),
				TEXT("spine_04_latissimus_r")
			};
			for (const TCHAR* Name : DefaultCorrectives)
			{
				const FName F(Name);
				if (RefSkel.FindBoneIndex(F) != INDEX_NONE)
				{
					AuditBones.AddUnique(F);
				}
			}
			// Generic non-MetaHuman fallback: sample up to 4 torso/clavicle bones if no MetaHuman pec bones exist
			if (AuditBones.IsEmpty())
			{
				static const TCHAR* GenericFallbacks[] = { TEXT("clavicle_l"), TEXT("clavicle_r"), TEXT("upperarm_l"), TEXT("upperarm_r") };
				for (const TCHAR* Name : GenericFallbacks)
				{
					const FName F(Name);
					if (RefSkel.FindBoneIndex(F) != INDEX_NONE)
					{
						AuditBones.AddUnique(F);
					}
				}
			}
		}

		if (AuditBones.IsEmpty())
		{
			Report.bPassed = false;
			Report.FailureCodes.AddUnique(TEXT("LOD_PARITY_NO_AUDITED_BONES"));
			Report.SummaryLog = FString::Printf(
				TEXT("[AgentDataOptics — LodPoseParity] FAIL (%s): No requested or fallback corrective bones exist on skeleton."),
				*Report.MeshName);
			return Report;
		}

		// Resolve external IKRetarget / CopyPoseFromMesh / LeaderPose driver when scrubbing an explicit animation
		// so multi-hop MetaHuman rigs and LeaderPose followers scrub the root driver without clobbering AnimBPs!
		TArray<USkeletalMeshComponent*> IntermediateAnimComps;
		USkeletalMeshComponent* ResolvedAnimDriver = OptionalAnimationAsset
			? ResolveExternalAnimationDriverComponent(TargetComponent, nullptr, &IntermediateAnimComps)
			: TargetComponent;
		if (!IsValid(ResolvedAnimDriver)) ResolvedAnimDriver = TargetComponent;
		const bool bUseExternalAnimDriver = (OptionalAnimationAsset != nullptr && ResolvedAnimDriver != TargetComponent);
		TWeakObjectPtr<USkeletalMeshComponent> WeakAnimDriver(ResolvedAnimDriver);

		// Snapshot ScrubComp's original state BEFORE ExternalDriverGuards mutates bEnableAnimation / flags!
		USkeletalMeshComponent* ScrubComp = bUseExternalAnimDriver ? ResolvedAnimDriver : TargetComponent;
		const EAnimationMode::Type OrigAnimMode = ScrubComp->GetAnimationMode();
		const FSingleAnimationPlayData OrigAnimData = ScrubComp->AnimationData;
		UAnimSingleNodeInstance* OrigSNI = (OrigAnimMode == EAnimationMode::AnimationSingleNode) ? ScrubComp->GetSingleNodeInstance() : nullptr;
		const bool bHadOrigSNI = (OrigSNI != nullptr);
		TWeakObjectPtr<UAnimationAsset> OrigSNIAsset = OrigSNI ? OrigSNI->GetCurrentAsset() : OrigAnimData.AnimToPlay.Get();
		const float OrigSNITime = OrigSNI ? OrigSNI->GetCurrentTime() : OrigAnimData.SavedPosition;
		const bool bOrigSNIPlaying = OrigSNI ? OrigSNI->IsPlaying() : OrigAnimData.bSavedPlaying;
		const bool bOrigSNILooping = OrigSNI ? OrigSNI->IsLooping() : OrigAnimData.bSavedLooping;
		const float OrigSNIPlayRate = OrigSNI ? OrigSNI->GetPlayRate() : OrigAnimData.SavedPlayRate;
		const bool bOrigHadAnimScriptInstance = (ScrubComp->GetAnimInstance() != nullptr);
		const bool bOrigDriverEnableAnim = ScrubComp->bEnableAnimation;
		const TArray<FTransform> OrigDriverComponentSpaceTransforms =
			(bUseExternalAnimDriver && !bOrigDriverEnableAnim && !ResolvedAnimDriver->LeaderPoseComponent.IsValid())
				? ResolvedAnimDriver->GetComponentSpaceTransforms()
				: TArray<FTransform>();

		TArray<TWeakObjectPtr<USkeletalMeshComponent>> WeakIntermediateComps;
		TArray<FScopedSkeletalAuditGuard> ExternalDriverGuards;
		if (bUseExternalAnimDriver)
		{
			FSkeletalAuditGuardOptions ExtOpts;
			ExtOpts.bEnableEditorAnimation = true;
			ExtOpts.bSuppressNotifies = true;
			ExtOpts.bDisableURO = true;
			ExtOpts.bUnpauseAnims = true;
			ExtOpts.bForceAlwaysTickPose = true;
			ExtOpts.bForceEnableAnimation = true;
			ExternalDriverGuards.Emplace(ResolvedAnimDriver, ExtOpts);
			for (USkeletalMeshComponent* IC : IntermediateAnimComps)
			{
				if (IsValid(IC) && IC != ResolvedAnimDriver && IC != TargetComponent)
				{
					WeakIntermediateComps.Add(IC);
					ExternalDriverGuards.Emplace(IC, ExtOpts);
				}
			}
		}

		// Save original target component state (and owner LODSync state) so audit is 100% read-only and non-destructive
		TWeakObjectPtr<USkeletalMeshComponent> WeakTarget(TargetComponent);
		ULODSyncComponent* OwnerLodSync = TargetComponent->GetOwner() ? TargetComponent->GetOwner()->FindComponentByClass<ULODSyncComponent>() : nullptr;
		TWeakObjectPtr<ULODSyncComponent> WeakOwnerLodSync(OwnerLodSync);
		const int32 OrigLodSyncForced = OwnerLodSync ? OwnerLodSync->ForcedLOD : -1;
		bool bModifiedOwnerLodSync = false;

		const int32 OrigRawForcedLod = LodParityDetail::GetRawForcedLodModel(TargetComponent);
		const int32 OrigPredictedLod = TargetComponent->GetPredictedLODLevel();
		const bool bOrigOverrideMinLod = TargetComponent->bOverrideMinLod;
		const int32 OrigMinLodModel = TargetComponent->MinLodModel;
		const EVisibilityBasedAnimTickOption OrigVisTick = TargetComponent->VisibilityBasedAnimTickOption;
#if WITH_EDITOR
		const bool bOrigUpdateAnimInEditor = TargetComponent->GetUpdateAnimationInEditor();
#endif
		const bool bOrigDisablePostProcess = TargetComponent->GetDisablePostProcessBlueprint();
		const bool bOrigEnableURO = TargetComponent->bEnableUpdateRateOptimizations;
		const bool bOrigSuppressNotifies = static_cast<bool>(TargetComponent->bSuppressNotifyEventDispatch);
		const bool bOrigPauseAnims = static_cast<bool>(TargetComponent->bPauseAnims);
		const bool bOrigEnableAnim = TargetComponent->bEnableAnimation;
		const bool bOrigForceRefPose = TargetComponent->bForceRefpose;
		const bool bOrigHadPostProcessInstance = (TargetComponent->PostProcessAnimInstance != nullptr);
		const bool bTemporarilyEnableAnim = (OptionalAnimationAsset != nullptr) && !bOrigEnableAnim;
		const TArray<FTransform> OrigComponentSpaceTransforms =
			(!bOrigEnableAnim && !TargetComponent->LeaderPoseComponent.IsValid())
				? TargetComponent->GetComponentSpaceTransforms()
				: TArray<FTransform>();
		TBitArray<> OrigValidMeshPoseTransforms;
		bool bOrigValidMeshPoseTransformsUpToDate = false;
		bool bOrigHasValidBoneTransform = false;
		static_cast<const LodParityDetail::FSkinnedMeshProtectedAccessor*>(static_cast<const USkinnedMeshComponent*>(TargetComponent))
			->SnapshotBoneTransformValidity(OrigValidMeshPoseTransforms, bOrigValidMeshPoseTransformsUpToDate, bOrigHasValidBoneTransform);

		struct FSavedAnimInstanceCurves
		{
			TMap<FName, float> Attr;
			TMap<FName, float> Morph;
			TMap<FName, float> Material;
		};
		auto CaptureAnimCurves = [](UAnimInstance* AnimInst) -> FSavedAnimInstanceCurves
		{
			FSavedAnimInstanceCurves C;
			if (AnimInst)
			{
				C.Attr = AnimInst->GetAnimationCurveList(EAnimCurveType::AttributeCurve);
				C.Morph = AnimInst->GetAnimationCurveList(EAnimCurveType::MorphTargetCurve);
				C.Material = AnimInst->GetAnimationCurveList(EAnimCurveType::MaterialCurve);
			}
			return C;
		};
		auto RestoreAnimCurves = [](UAnimInstance* AnimInst, const FSavedAnimInstanceCurves& C)
		{
			if (!AnimInst) return;
			FAnimationEvaluationContext EmptyEvalCtx;
			// Two passes: pass 1 clears AnimationCurves (moving old material keys to MaterialParametersToClear),
			// pass 2 clears MaterialParametersToClear.
			AnimInst->UpdateCurvesToEvaluationContext(EmptyEvalCtx);
			AnimInst->UpdateCurvesToEvaluationContext(EmptyEvalCtx);
			TSet<FName> RestoredKeys;
			for (const TPair<FName, float>& Pair : C.Attr)
			{
				RestoredKeys.Add(Pair.Key);
				AnimInst->AddCurveValue(Pair.Key, Pair.Value, C.Morph.Contains(Pair.Key), C.Material.Contains(Pair.Key));
			}
			for (const TPair<FName, float>& Pair : C.Morph)
			{
				if (!RestoredKeys.Contains(Pair.Key))
				{
					RestoredKeys.Add(Pair.Key);
					AnimInst->AddCurveValue(Pair.Key, Pair.Value, true, C.Material.Contains(Pair.Key));
				}
			}
			for (const TPair<FName, float>& Pair : C.Material)
			{
				if (!RestoredKeys.Contains(Pair.Key))
				{
					AnimInst->AddCurveValue(Pair.Key, Pair.Value, false, true);
				}
			}
		};
		const FSavedAnimInstanceCurves OrigMainAnimCurves = bTemporarilyEnableAnim
			? CaptureAnimCurves(TargetComponent->GetAnimInstance())
			: FSavedAnimInstanceCurves();
		const FSavedAnimInstanceCurves OrigPostProcessAnimCurves = bTemporarilyEnableAnim
			? CaptureAnimCurves(TargetComponent->PostProcessAnimInstance)
			: FSavedAnimInstanceCurves();

		struct FSavedMeshSurfaceState
		{
			TWeakObjectPtr<USkinnedMeshComponent> Comp;
			FMorphTargetWeightMap ActiveMorphTargets;
			TArray<float> MorphTargetWeights;
			TArray<TWeakObjectPtr<UMaterialInterface>> OverrideMaterials;
			TArray<TWeakObjectPtr<UMaterialInterface>> MaterialSlotsOverlayMaterial;
			TArray<TPair<TWeakObjectPtr<UMaterialInstanceDynamic>, TArray<FScalarParameterValue>>> SavedMidScalars;
		};
		auto CaptureSurfaceState = [](USkinnedMeshComponent* InComp) -> FSavedMeshSurfaceState
		{
			FSavedMeshSurfaceState S;
			S.Comp = InComp;
			S.ActiveMorphTargets = InComp->ActiveMorphTargets;
			S.MorphTargetWeights = InComp->MorphTargetWeights;
			S.OverrideMaterials.Reserve(InComp->OverrideMaterials.Num());
			S.MaterialSlotsOverlayMaterial.Reserve(InComp->MaterialSlotsOverlayMaterial.Num());
			TSet<UMaterialInstanceDynamic*> SeenMids;
			for (UMaterialInterface* Mat : InComp->OverrideMaterials)
			{
				S.OverrideMaterials.Add(Mat);
				if (UMaterialInstanceDynamic* Mid = Cast<UMaterialInstanceDynamic>(Mat); Mid && !SeenMids.Contains(Mid))
				{
					SeenMids.Add(Mid);
					S.SavedMidScalars.Emplace(Mid, Mid->ScalarParameterValues);
				}
			}
			for (UMaterialInterface* OverlayMat : InComp->MaterialSlotsOverlayMaterial)
			{
				S.MaterialSlotsOverlayMaterial.Add(OverlayMat);
				if (UMaterialInstanceDynamic* Mid = Cast<UMaterialInstanceDynamic>(OverlayMat); Mid && !SeenMids.Contains(Mid))
				{
					SeenMids.Add(Mid);
					S.SavedMidScalars.Emplace(Mid, Mid->ScalarParameterValues);
				}
			}
			return S;
		};
		auto RestoreSurfaceState = [](const FSavedMeshSurfaceState& S, bool bRestoreMorphs)
		{
			USkinnedMeshComponent* Comp = S.Comp.Get();
			if (!IsValid(Comp)) return;
			if (bRestoreMorphs)
			{
				Comp->ActiveMorphTargets = S.ActiveMorphTargets;
				Comp->MorphTargetWeights = S.MorphTargetWeights;
			}
			// Never call EmptyOverrideMaterials() because UE 5.9's EmptyOverrideMaterials() also wipes
			// MaterialSlotsOverlayMaterial! Restore OverrideMaterials and MaterialSlotsOverlayMaterial independently.
			const int32 OrigMatCount = S.OverrideMaterials.Num();
			const bool bOverrideSizeChanged = (Comp->OverrideMaterials.Num() != OrigMatCount);
			for (int32 m = 0; m < OrigMatCount; ++m)
			{
				UMaterialInterface* OrigMat = S.OverrideMaterials[m].Get();
				if (!Comp->OverrideMaterials.IsValidIndex(m) || Comp->OverrideMaterials[m] != OrigMat)
				{
					Comp->SetMaterial(m, OrigMat);
				}
			}
			for (int32 m = Comp->OverrideMaterials.Num() - 1; m >= OrigMatCount; --m)
			{
				Comp->SetMaterial(m, nullptr);
			}
			if (bOverrideSizeChanged)
			{
				// SetMaterial(m, nullptr) above already marked cached parameter name indices dirty.
				Comp->OverrideMaterials.SetNum(OrigMatCount);
				Comp->MarkRenderStateDirty();
			}
			bool bOverlayChanged = (Comp->MaterialSlotsOverlayMaterial.Num() != S.MaterialSlotsOverlayMaterial.Num());
			if (!bOverlayChanged)
			{
				for (int32 m = 0; m < S.MaterialSlotsOverlayMaterial.Num(); ++m)
				{
					if (Comp->MaterialSlotsOverlayMaterial[m] != S.MaterialSlotsOverlayMaterial[m].Get())
					{
						bOverlayChanged = true;
						break;
					}
				}
			}
			if (bOverlayChanged)
			{
				Comp->EmptyMaterialSlotsOverlayMaterial();
				if (S.MaterialSlotsOverlayMaterial.Num() > 0)
				{
					TArray<TObjectPtr<UMaterialInterface>> RestoredOverlays;
					RestoredOverlays.Reserve(S.MaterialSlotsOverlayMaterial.Num());
					for (const TWeakObjectPtr<UMaterialInterface>& OverlayWeak : S.MaterialSlotsOverlayMaterial)
					{
						RestoredOverlays.Add(OverlayWeak.Get());
					}
					Comp->ApplyMaterialSlotsOverlayMaterial(RestoredOverlays);
				}
			}
			for (const TPair<TWeakObjectPtr<UMaterialInstanceDynamic>, TArray<FScalarParameterValue>>& MidEntry : S.SavedMidScalars)
			{
				UMaterialInstanceDynamic* Mid = MidEntry.Key.Get();
				if (!IsValid(Mid)) continue;
				const TArray<FScalarParameterValue>& OrigScalars = MidEntry.Value;
				bool bScalarsChanged = (Mid->ScalarParameterValues.Num() != OrigScalars.Num());
				if (!bScalarsChanged)
				{
					for (int32 k = 0; k < OrigScalars.Num(); ++k)
					{
						if (!(Mid->ScalarParameterValues[k].ParameterInfo == OrigScalars[k].ParameterInfo) ||
							Mid->ScalarParameterValues[k].ParameterValue != OrigScalars[k].ParameterValue)
						{
							bScalarsChanged = true;
							break;
						}
					}
				}
				if (bScalarsChanged)
				{
					TArray<FMaterialParameterInfo> AddedParams;
					for (const FScalarParameterValue& Cur : Mid->ScalarParameterValues)
					{
						const bool bWasOrig = OrigScalars.ContainsByPredicate([&Cur](const FScalarParameterValue& Orig)
						{
							return Orig.ParameterInfo == Cur.ParameterInfo;
						});
						if (!bWasOrig)
						{
							AddedParams.Add(Cur.ParameterInfo);
						}
					}
					for (const FMaterialParameterInfo& AddedInfo : AddedParams)
					{
						float ParentVal = 0.0f;
						if (Mid->Parent)
						{
							Mid->Parent->GetScalarParameterValue(AddedInfo, ParentVal);
						}
						Mid->SetScalarParameterValueByInfo(AddedInfo, ParentVal);
					}
					for (const FScalarParameterValue& Orig : OrigScalars)
					{
						Mid->SetScalarParameterValueByInfo(Orig.ParameterInfo, Orig.ParameterValue);
					}
				}
			}
			Comp->MarkRenderDynamicDataDirty();
		};
		TArray<FSavedMeshSurfaceState> SavedSurfaceStates;
		if (OptionalAnimationAsset)
		{
			SavedSurfaceStates.Add(CaptureSurfaceState(TargetComponent));
			for (const TWeakObjectPtr<USkinnedMeshComponent>& FollowerWeak : TargetComponent->GetFollowerPoseComponents())
			{
				if (USkinnedMeshComponent* Follower = FollowerWeak.Get(); IsValid(Follower) && Follower != TargetComponent)
				{
					SavedSurfaceStates.Add(CaptureSurfaceState(Follower));
				}
			}
		}

		ON_SCOPE_EXIT
		{
			if (ULODSyncComponent* LiveSync = WeakOwnerLodSync.Get(); IsValid(LiveSync) && bModifiedOwnerLodSync)
			{
				LiveSync->ForcedLOD = OrigLodSyncForced;
				LiveSync->UpdateLOD();
			}
			USkeletalMeshComponent* LiveTarget = WeakTarget.Get();
			if (!IsValid(LiveTarget))
			{
				return;
			}
			LiveTarget->SetForcedLOD(OrigRawForcedLod);
			LiveTarget->bOverrideMinLod = bOrigOverrideMinLod;
			LiveTarget->MinLodModel = OrigMinLodModel;
			LiveTarget->SetPredictedLODLevel(OrigPredictedLod);
			if (OptionalAnimationAsset)
			{
				USkeletalMeshComponent* LiveScrub = bUseExternalAnimDriver ? WeakAnimDriver.Get() : LiveTarget;
				if (IsValid(LiveScrub))
				{
					LiveScrub->bEnableAnimation = true;
					const bool bScrubHadOrigEnable = bUseExternalAnimDriver ? bOrigDriverEnableAnim : bOrigEnableAnim;
					if (OrigAnimMode == EAnimationMode::AnimationSingleNode)
					{
						if (!bScrubHadOrigEnable && !bOrigHadAnimScriptInstance)
						{
							LiveScrub->AnimationData = OrigAnimData;
							LiveScrub->ClearAnimScriptInstance();
						}
						else
						{
							if (LiveScrub->GetAnimationMode() != EAnimationMode::AnimationSingleNode)
							{
								LiveScrub->SetAnimationMode(EAnimationMode::AnimationSingleNode);
							}
							LiveScrub->AnimationData = OrigAnimData;
							UAnimationAsset* RestoreAsset = bHadOrigSNI ? OrigSNIAsset.Get() : OrigAnimData.AnimToPlay.Get();
							LiveScrub->SetAnimation(RestoreAsset);
							LiveScrub->SetPlayRate(OrigSNIPlayRate);
							LiveScrub->SetPosition(OrigSNITime, /*bFireNotifies=*/false);
							if (bOrigSNIPlaying)
							{
								LiveScrub->Play(bOrigSNILooping);
							}
							else
							{
								LiveScrub->Stop();
								if (UAnimSingleNodeInstance* RestoredSNI = LiveScrub->GetSingleNodeInstance())
								{
									RestoredSNI->SetLooping(bOrigSNILooping);
								}
							}
						}
					}
					else
					{
						LiveScrub->AnimationData = OrigAnimData;
						if (!bScrubHadOrigEnable && !bOrigHadAnimScriptInstance)
						{
							if (LiveScrub->GetAnimationMode() != OrigAnimMode)
							{
								static_cast<LodParityDetail::FSkeletalMeshProtectedAccessor*>(LiveScrub)->RestoreAnimationModeSilently(OrigAnimMode);
							}
							else
							{
								LiveScrub->ClearAnimScriptInstance();
							}
						}
						else if (LiveScrub->GetAnimationMode() != OrigAnimMode)
						{
							LiveScrub->SetAnimationMode(OrigAnimMode);
							if (!WeakTarget.IsValid())
							{
								return;
							}
						}
					}
					if (bUseExternalAnimDriver)
					{
						if (USkeletalMeshComponent* D = WeakAnimDriver.Get(); IsValid(D))
						{
							if (bOrigDriverEnableAnim)
							{
								D->TickPose(0.0f, /*bNeedsValidRootMotion=*/false);
								if (USkeletalMeshComponent* D2 = WeakAnimDriver.Get(); IsValid(D2))
								{
									D2->RefreshBoneTransforms();
									if (USkeletalMeshComponent* D3 = WeakAnimDriver.Get(); IsValid(D3))
									{
										FinalizeBoneTransformsAndRefreshFollowers(D3, /*bMarkRenderDirty=*/true);
									}
								}
							}
							else
							{
								// Restore disabled driver's exact pre-audit CS pose instead of re-evaluating animation!
								if (!WriteComponentSpaceTransformsAndRefreshFollowers(D, OrigDriverComponentSpaceTransforms))
								{
									FinalizeBoneTransformsAndRefreshFollowers(D, /*bMarkRenderDirty=*/true);
								}
							}
						}
						for (const TWeakObjectPtr<USkeletalMeshComponent>& WeakIC : WeakIntermediateComps)
						{
							if (USkeletalMeshComponent* IC = WeakIC.Get(); IsValid(IC))
							{
								IC->TickPose(0.0f, /*bNeedsValidRootMotion=*/false);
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
					}
				}
				if (!WeakTarget.IsValid())
				{
					return;
				}
				LiveTarget = WeakTarget.Get();
				if (!bOrigEnableAnim && !bOrigHadPostProcessInstance && LiveTarget->PostProcessAnimInstance)
				{
					LiveTarget->PostProcessAnimInstance->EndNotifyStates();
					LiveTarget->PostProcessAnimInstance->UninitializeAnimation();
					LiveTarget->PostProcessAnimInstance = nullptr;
				}
			}
			const int32 RestoreLod = (OrigRawForcedLod > 0) ? (OrigRawForcedLod - 1) : FMath::Max(0, OrigPredictedLod);
			if (bOrigEnableAnim)
			{
				LiveTarget->RecalcRequiredBones(RestoreLod);
				LiveTarget->bForceRefpose = bOrigForceRefPose;
				LiveTarget->SetDisablePostProcessBlueprint(bOrigDisablePostProcess);
				LiveTarget->TickPose(0.0f, /*bNeedsValidRootMotion=*/false);
				if (!WeakTarget.IsValid())
				{
					return;
				}
				LiveTarget->RefreshBoneTransforms();
				if (!WeakTarget.IsValid())
				{
					return;
				}
				// Restore leader + follower morphs, override materials, slot overlays, and MID scalars AFTER
				// RefreshBoneTransforms() so UE 5.9's MaterialParametersToClear flush does not clobber pre-audit
				// MID overrides to parent defaults, re-create leaked MIDs, or leave stale audited morphs on followers.
				for (const FSavedMeshSurfaceState& Saved : SavedSurfaceStates)
				{
					RestoreSurfaceState(Saved, /*bRestoreMorphs=*/true);
				}
				LiveTarget->UpdateChildTransforms(EUpdateTransformFlags::OnlyUpdateIfUsingSocket);
				LiveTarget->RefreshFollowerComponents();
			}
			else if (bTemporarilyEnableAnim)
			{
				// Flush audited curves out of AnimScriptInstance/PostProcessAnimInstance proxies BEFORE
				// ApplyEditedComponentSpaceTransforms() so future Follower->UpdateFollowerComponent() or
				// RefreshCurves() calls never re-push audited clip curves onto followers.
				RestoreAnimCurves(LiveTarget->GetAnimInstance(), OrigMainAnimCurves);
				RestoreAnimCurves(LiveTarget->PostProcessAnimInstance, OrigPostProcessAnimCurves);

				// Restore exact pre-audit ComponentSpaceTransforms + ValidMeshPoseTransforms mask (preserving either
				// RefPose or any frozen non-RefPose verbatim), morph targets, material curves, and follower/socket sync.
				LiveTarget->RecalcRequiredBones(RestoreLod);
				LiveTarget->bForceRefpose = bOrigForceRefPose;
				LiveTarget->SetDisablePostProcessBlueprint(bOrigDisablePostProcess);
				LiveTarget->bEnableAnimation = false;
				auto* SkinnedAcc = static_cast<LodParityDetail::FSkinnedMeshProtectedAccessor*>(static_cast<USkinnedMeshComponent*>(LiveTarget));
#if WITH_EDITOR
				if (!LiveTarget->LeaderPoseComponent.IsValid() &&
					OrigComponentSpaceTransforms.Num() > 0 &&
					LiveTarget->GetEditableComponentSpaceTransforms().Num() == OrigComponentSpaceTransforms.Num())
				{
					LiveTarget->GetEditableComponentSpaceTransforms() = OrigComponentSpaceTransforms;
					LiveTarget->ApplyEditedComponentSpaceTransforms();
				}
				SkinnedAcc->RestoreBoneTransformValidity(OrigValidMeshPoseTransforms, bOrigValidMeshPoseTransformsUpToDate, bOrigHasValidBoneTransform);
#else
				SkinnedAcc->ApplySavedComponentSpaceTransformsNonEditor(
					OrigComponentSpaceTransforms, OrigValidMeshPoseTransforms, bOrigValidMeshPoseTransformsUpToDate, bOrigHasValidBoneTransform);
#endif
				for (const FSavedMeshSurfaceState& Saved : SavedSurfaceStates)
				{
					RestoreSurfaceState(Saved, /*bRestoreMorphs=*/true);
				}
				LiveTarget->UpdateChildTransforms(EUpdateTransformFlags::OnlyUpdateIfUsingSocket);
				LiveTarget->RefreshFollowerComponents();
			}
			else
			{
				LiveTarget->bForceRefpose = bOrigForceRefPose;
				LiveTarget->SetDisablePostProcessBlueprint(bOrigDisablePostProcess);
			}
			if (OptionalAnimationAsset)
			{
				ResetActorClothSimulationsAfterPoseRestore(LiveTarget->GetOwner(), LiveTarget);
				if (!WeakTarget.IsValid())
				{
					return;
				}
				LiveTarget = WeakTarget.Get();
			}
			LiveTarget->bEnableAnimation = bOrigEnableAnim;
			LiveTarget->VisibilityBasedAnimTickOption = OrigVisTick;
#if WITH_EDITOR
			LiveTarget->SetUpdateAnimationInEditor(bOrigUpdateAnimInEditor);
#endif
			LiveTarget->bEnableUpdateRateOptimizations = bOrigEnableURO;
			LiveTarget->bSuppressNotifyEventDispatch = bOrigSuppressNotifies;
			LiveTarget->bPauseAnims = bOrigPauseAnims;
			LiveTarget->UpdateLODStatus();
			LiveTarget->MarkRenderStateDirty();
			if (LiveTarget->IsRegistered())
			{
				LiveTarget->RecreateRenderState_Concurrent();
			}
		};

		// Synchronously enable bEnableAnimation and clear bForceRefpose ONLY when an explicit animation asset is
		// supplied (otherwise respect bEnableAnimation=false / bForceRefpose=true so a read-only audit never
		// evaluates or mutates a disabled/frozen component's pose).
		if (OptionalAnimationAsset)
		{
			TargetComponent->bEnableAnimation = true;
			TargetComponent->bForceRefpose = false;
		}
		if (bOrigEnableAnim || OptionalAnimationAsset != nullptr)
		{
			TargetComponent->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
#if WITH_EDITOR
			TargetComponent->SetUpdateAnimationInEditor(true);
#endif
			TargetComponent->SetDisablePostProcessBlueprint(false);
			TargetComponent->bEnableUpdateRateOptimizations = false;
			TargetComponent->bSuppressNotifyEventDispatch = true;
			TargetComponent->bPauseAnims = false;
		}

		auto EvaluateAtLod = [&](int32 LodIdx)
		{
			USkeletalMeshComponent* LiveTarget = WeakTarget.Get();
			if (!IsValid(LiveTarget)) return;
			if (ULODSyncComponent* LiveSync = WeakOwnerLodSync.Get(); IsValid(LiveSync) && LiveSync->ForcedLOD != -1)
			{
				LiveSync->ForcedLOD = -1;
				bModifiedOwnerLodSync = true;
			}
			LiveTarget->SetForcedLOD(LodIdx + 1);
			LiveTarget->bOverrideMinLod = true;
			LiveTarget->MinLodModel = LodIdx;
			LiveTarget->SetPredictedLODLevel(LodIdx);
			if (LiveTarget->bEnableAnimation)
			{
				LiveTarget->RecalcRequiredBones(LodIdx);
			}
			if (OptionalAnimationAsset)
			{
				if (USkeletalMeshComponent* LiveScrub = bUseExternalAnimDriver ? WeakAnimDriver.Get() : WeakTarget.Get(); IsValid(LiveScrub))
				{
					// Explicit setup (instead of OverrideAnimationData) because SetAnimationMode is a no-op when
					// ScrubComp is already in AnimationSingleNode, which otherwise ignores OptionalAnimationAsset/SampleTimeSec
					// and advances any playing clip by 32 ms per LOD! Also initialize SNI if the component was registered
					// with bEnableAnimation=false while already in AnimationSingleNode mode (AnimScriptInstance==nullptr).
					if (LiveScrub->GetAnimationMode() != EAnimationMode::AnimationSingleNode)
					{
						LiveScrub->SetAnimationMode(EAnimationMode::AnimationSingleNode);
					}
					else if (!LiveScrub->GetSingleNodeInstance())
					{
						LiveScrub->InitializeAnimScriptInstance(/*bForceReinit=*/true);
					}
					LiveScrub = bUseExternalAnimDriver ? WeakAnimDriver.Get() : WeakTarget.Get();
					if (IsValid(LiveScrub))
					{
						LiveScrub->SetAnimation(OptionalAnimationAsset);
						LiveScrub->SetPlayRate(0.0f);
						LiveScrub->Stop();
						LiveScrub->SetPosition(SampleTimeSec, /*bFireNotifies=*/false);
					}
				}
				LiveTarget = WeakTarget.Get();
				if (!IsValid(LiveTarget)) return;
			}
			// Visibility pulse + explicit UpdateLODStatus/RecreateRenderState_Concurrent forces SkinnedMeshComponent
			// & PostProcessAnimInstance (RigLogic) to re-evaluate RequiredBones and DNA variable joints at LodIdx
			// even when bVisible == false!
			if (LiveTarget->IsRegistered())
			{
				const bool bWasVisFlag = LiveTarget->GetVisibleFlag();
				LiveTarget->SetVisibility(false, false);
				LiveTarget->SetVisibility(bWasVisFlag, false);
				LiveTarget->UpdateLODStatus();
				LiveTarget->RecreateRenderState_Concurrent();
			}
			if (LiveTarget->bEnableAnimation)
			{
				// Use zero dt when sampling the live animation so LOD 0..N-1 compare the exact same timestamp!
				const float EvalDt = OptionalAnimationAsset ? 0.016f : 0.0f;
				auto TickChainOnce = [&]()
				{
					if (bUseExternalAnimDriver)
					{
						if (USkeletalMeshComponent* D = WeakAnimDriver.Get(); IsValid(D))
						{
							D->TickPose(EvalDt, /*bNeedsValidRootMotion=*/false);
							if (USkeletalMeshComponent* D2 = WeakAnimDriver.Get(); IsValid(D2))
							{
								D2->RefreshBoneTransforms();
								FinalizeBoneTransformsAndRefreshFollowers(D2, /*bMarkRenderDirty=*/true);
							}
						}
						for (const TWeakObjectPtr<USkeletalMeshComponent>& WeakIC : WeakIntermediateComps)
						{
							if (USkeletalMeshComponent* IC = WeakIC.Get(); IsValid(IC))
							{
								IC->TickPose(EvalDt, /*bNeedsValidRootMotion=*/false);
								if (USkeletalMeshComponent* IC2 = WeakIC.Get(); IsValid(IC2))
								{
									IC2->RefreshBoneTransforms();
									FinalizeBoneTransformsAndRefreshFollowers(IC2, /*bMarkRenderDirty=*/true);
								}
							}
						}
					}
					if (!WeakTarget.IsValid()) return;
					LiveTarget = WeakTarget.Get();
					LiveTarget->TickPose(EvalDt, /*bNeedsValidRootMotion=*/false);
					if (!WeakTarget.IsValid()) return;
					LiveTarget->RefreshBoneTransforms();
					if (!WeakTarget.IsValid()) return;
					FinalizeBoneTransformsAndRefreshFollowers(LiveTarget, /*bMarkRenderDirty=*/true);
				};
				TickChainOnce();
				if (!WeakTarget.IsValid()) return;
				TickChainOnce();
			}
		};

		// Warm up LOD 0 first so LOD 0 isn't stale from any prior frame
		EvaluateAtLod(0);
		const USkinnedMeshComponent* TransformSource = !WeakTarget.IsValid()
			? nullptr
			: (TargetComponent->LeaderPoseComponent.IsValid() ? TargetComponent->LeaderPoseComponent.Get() : TargetComponent);
		if (!WeakTarget.IsValid() || !TargetComponent->IsRegistered() || !TransformSource ||
			!LodParityDetail::FSkinnedMeshProtectedAccessor::ReadAreBoneTransformsValid(TransformSource) ||
			TransformSource->GetNumComponentSpaceTransforms() == 0)
		{
			Report.bPassed = false;
			Report.FailureCodes.AddUnique(TEXT("LOD_PARITY_INVALID_COMPONENT"));
			Report.SummaryLog = FString::Printf(
				TEXT("[AgentDataOptics — LodPoseParity] FAIL (%s): TargetComponent is unregistered or has invalid/uninitialized ComponentSpaceTransforms (valid=%d count=%d)."),
				*Report.MeshName,
				LodParityDetail::FSkinnedMeshProtectedAccessor::ReadAreBoneTransformsValid(TransformSource) ? 1 : 0,
				TransformSource ? TransformSource->GetNumComponentSpaceTransforms() : 0);
			return Report;
		}

		// Precompute ref-pose component-space bone locations so bZeroOriginCollapsed stays accurate even when
		// ReferenceBoneName falls back to bone 0 (root at component origin).
		TMap<FName, bool> BoneNonZeroInRefPose;
		for (const FName& BoneName : AuditBones)
		{
			const int32 BIdx = RefSkel.FindBoneIndex(BoneName);
			bool bNonZeroRef = false;
			if (BIdx != INDEX_NONE)
			{
				FTransform Acc = FTransform::Identity;
				const TArray<FTransform>& RefPose = RefSkel.GetRefBonePose();
				int32 Cur = BIdx;
				int32 Guard = 0;
				while (Cur != INDEX_NONE && RefPose.IsValidIndex(Cur) && Guard++ < 512)
				{
					Acc = Acc * RefPose[Cur];
					const int32 Parent = RefSkel.GetParentIndex(Cur);
					if (Parent == Cur) break;
					Cur = Parent;
				}
				bNonZeroRef = !Acc.GetLocation().IsNearlyZero(1.0);
			}
			BoneNonZeroInRefPose.Add(BoneName, bNonZeroRef);
		}

		TMap<FName, bool> Lod0Present;
		TMap<FName, FVector> Lod0RelPosCm;
		TMap<FName, int32> Lod0WeightCounts;
		int32 Lod0PresentCount = 0;
		bool bHasActiveDeformerAtLod0 = false;

		for (int32 LodIdx = 0; LodIdx < Report.NumLods; ++LodIdx)
		{
			EvaluateAtLod(LodIdx);
			if (!WeakTarget.IsValid()) break;

			const bool bDeformerActiveAtLod =
				(TargetComponent->GetMeshDeformerInstanceForLOD(LodIdx) != nullptr) ||
				TargetComponent->HasMeshDeformer(LodIdx);
			if (LodIdx == 0)
			{
				bHasActiveDeformerAtLod0 = bDeformerActiveAtLod;
			}
			else if (bHasActiveDeformerAtLod0 && !bDeformerActiveAtLod && !Report.bDetectedMeshDeformerLodDropOff)
			{
				Report.bDetectedMeshDeformerLodDropOff = true;
				Report.MeshDeformerDropOffLod = LodIdx;
			}

			const USkinnedMeshComponent* LodTransformSource = TargetComponent->LeaderPoseComponent.IsValid()
				? TargetComponent->LeaderPoseComponent.Get()
				: TargetComponent;
			if (!LodTransformSource || !LodParityDetail::FSkinnedMeshProtectedAccessor::ReadAreBoneTransformsValid(LodTransformSource))
			{
				Report.FailureCodes.AddUnique(TEXT("LOD_PARITY_INVALID_COMPONENT"));
				break;
			}

			const FVector RefPos = (RefBoneIdx != INDEX_NONE)
				? TargetComponent->GetBoneTransform(RefBoneIdx, FTransform::Identity).GetLocation()
				: FVector::ZeroVector;

			TArray<FBoneIndexType> ScratchRequiredBones;
			TArray<FBoneIndexType> ScratchFillRequiredBones;
			if (!TargetComponent->bEnableAnimation)
			{
				TargetComponent->ComputeRequiredBones(ScratchRequiredBones, ScratchFillRequiredBones, LodIdx, /*bIgnorePhysicsAsset=*/false);
			}
			const TArray<FBoneIndexType>& RequiredBones = TargetComponent->bEnableAnimation
				? TargetComponent->RequiredBones
				: ScratchRequiredBones;

			for (const FName& BoneName : AuditBones)
			{
				const int32 BoneIdx = RefSkel.FindBoneIndex(BoneName);
				FLodBoneDriftSample Sample;
				Sample.LodIndex = LodIdx;
				Sample.BoneName = BoneName.ToString();
				Sample.bListedInBonesToRemove = LodParityDetail::IsBoneListedInBonesToRemove(SkelMesh, LodIdx, BoneName);
				Sample.WeightedVertexCountInLod = LodParityDetail::CountBoneWeightedVerticesInLod(SkelMesh, LodIdx, BoneIdx);

				const FVector BonePos = (BoneIdx != INDEX_NONE)
					? TargetComponent->GetBoneTransform(BoneIdx, FTransform::Identity).GetLocation()
					: FVector::ZeroVector;
				const bool bInRequired = (BoneIdx != INDEX_NONE) && (RequiredBones.IsEmpty() || RequiredBones.Contains(static_cast<FBoneIndexType>(BoneIdx)));
				const bool bZeroOriginCollapsed = BonePos.IsNearlyZero(1.0e-3) && BoneNonZeroInRefPose.FindRef(BoneName);
				Sample.bBonePresentInLod = bInRequired && !bZeroOriginCollapsed && !Sample.bListedInBonesToRemove;
				Sample.RelativePosToRefBoneCm = BonePos - RefPos;

				if (LodIdx == 0)
				{
					Lod0Present.Add(BoneName, Sample.bBonePresentInLod);
					Lod0RelPosCm.Add(BoneName, Sample.RelativePosToRefBoneCm);
					Lod0WeightCounts.Add(BoneName, Sample.WeightedVertexCountInLod);
					if (Sample.bBonePresentInLod)
					{
						++Lod0PresentCount;
					}
					else if (Sample.bListedInBonesToRemove)
					{
						Report.StrippedBoneNames.AddUnique(FString::Printf(TEXT("%s@LOD0"), *Sample.BoneName));
						Report.FailureCodes.AddUnique(TEXT("SKELETAL_LOD_BONE_STRIPPED"));
						if (LodParityDetail::IsPectoralBoneName(BoneName))
						{
							Report.FailureCodes.AddUnique(TEXT("METAHUMAN_BREAST_LOD_WEIGHTS_DROPPED"));
						}
						if (Report.WorstBoneName.IsEmpty())
						{
							Report.WorstBoneName = Sample.BoneName;
						}
					}
				}
				else
				{
					const bool bPresentAtLod0 = Lod0Present.FindRef(BoneName);
					const FVector BaseRel = Lod0RelPosCm.FindRef(BoneName);
					const int32 Lod0Weights = Lod0WeightCounts.FindRef(BoneName);

					if (!Sample.bBonePresentInLod)
					{
						if (bPresentAtLod0)
						{
							Report.StrippedBoneNames.AddUnique(FString::Printf(TEXT("%s@LOD%d"), *Sample.BoneName, LodIdx));
							Report.FailureCodes.AddUnique(TEXT("SKELETAL_LOD_BONE_STRIPPED"));
							if (LodParityDetail::IsPectoralBoneName(BoneName))
							{
								Report.FailureCodes.AddUnique(TEXT("METAHUMAN_BREAST_LOD_WEIGHTS_DROPPED"));
							}
							if (Report.WorstLodIndex == 0)
							{
								Report.WorstLodIndex = LodIdx;
								Report.WorstBoneName = Sample.BoneName;
							}
						}
					}
					else if (bPresentAtLod0)
					{
						const FVector DiffCm = Sample.RelativePosToRefBoneCm - BaseRel;
						Sample.DeltaVsLod0Mm = static_cast<float>(DiffCm.Size() * 10.0);
						Sample.VerticalDeltaVsLod0Mm = static_cast<float>(DiffCm.Z * 10.0);

						if (Sample.DeltaVsLod0Mm > Report.MaxBoneDriftMm)
						{
							Report.MaxBoneDriftMm = Sample.DeltaVsLod0Mm;
							Report.WorstLodIndex = LodIdx;
							Report.WorstBoneName = Sample.BoneName;
						}
						if (FMath::Abs(Sample.VerticalDeltaVsLod0Mm) > FMath::Abs(Report.MaxVerticalDriftMm))
						{
							Report.MaxVerticalDriftMm = Sample.VerticalDeltaVsLod0Mm;
						}

						if (Sample.DeltaVsLod0Mm > MaxAllowedDriftMm)
						{
							if (LodParityDetail::IsPectoralBoneName(BoneName))
							{
								Report.FailureCodes.AddUnique(TEXT("METAHUMAN_BREAST_LOD_POSE_DRIFT"));
							}
							else
							{
								Report.FailureCodes.AddUnique(TEXT("SKELETAL_LOD_CORRECTIVE_DRIFT"));
							}
						}
					}

					if (Lod0Weights > 0 && Sample.WeightedVertexCountInLod == 0)
					{
						Report.WeightDroppedLodsSummary.AddUnique(FString::Printf(TEXT("%s@LOD%d(0_verts_vs_LOD0=%d)"), *Sample.BoneName, LodIdx, Lod0Weights));
						if (LodParityDetail::IsPectoralBoneName(BoneName))
						{
							Report.FailureCodes.AddUnique(TEXT("METAHUMAN_BREAST_LOD_WEIGHTS_DROPPED"));
						}
					}
				}

				Report.Samples.Add(MoveTemp(Sample));
			}
		}

		// Never silently pass if zero audited bones were present/valid at LOD 0
		if (Lod0PresentCount == 0 && AuditBones.Num() > 0)
		{
			Report.FailureCodes.AddUnique(TEXT("SKELETAL_LOD_BONE_STRIPPED"));
		}

		// Optional 4-panel diagnostic strip on the worst drifting LOD around the pectoral/worst bone!
		if (!OptionalDiagnosticStripPngPath.IsEmpty() && Report.bUsedHardwareRhi && WeakTarget.IsValid())
		{
			const int32 CaptureLod = (Report.WorstLodIndex > 0) ? Report.WorstLodIndex : FMath::Min(2, Report.NumLods - 1);
			EvaluateAtLod(CaptureLod);
			if (WeakTarget.IsValid())
			{
				const FName FocusBone = !Report.WorstBoneName.IsEmpty() ? FName(*Report.WorstBoneName) : (AuditBones.Num() > 0 ? AuditBones[0] : ResolvedRefBone);
				FVector FocusWorld = TargetComponent->Bounds.Origin;
				if (FocusBone != NAME_None)
				{
					TryGetValidBoneWorldLocation(TargetComponent, FocusBone, FocusWorld, /*bAllowRefPoseFallback=*/true);
				}
				// Side-profile camera revealing vertical breast / chest silhouette clearly without raised-arm occlusion
				const FVector CompForward = TargetComponent->GetComponentTransform().TransformVectorNoScale(FVector(0.0, 1.0, 0.0)).GetSafeNormal();
				const FVector CompRight = TargetComponent->GetComponentTransform().TransformVectorNoScale(FVector(1.0, 0.0, 0.0)).GetSafeNormal();
				const FVector CamDir = (CompRight * 0.96 + CompForward * 0.28).GetSafeNormal();
				const FVector CamLoc = FocusWorld + CamDir * 60.0;
				const FRotator CamRot = (FocusWorld - CamLoc).Rotation();

				const FMeshValidationStamp StripStamp = RunMeshDataOptics(
					TargetComponent,
					FocusWorld,
					CompForward,
					18.0f,
					OptionalDiagnosticStripPngPath,
					CamLoc,
					CamRot,
					28.0f,
					nullptr,
					FMath::Clamp(Resolution, 128, 1024));
				if (!StripStamp.DiagnosticStripPngPath.IsEmpty())
				{
					Report.DiagnosticStripPngPath = StripStamp.DiagnosticStripPngPath;
				}
			}
		}

		// Component state is restored automatically via ON_SCOPE_EXIT above.
		Report.bPassed = Report.FailureCodes.IsEmpty();
		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — LodPoseParity] %s (%s) | LODs=%d RefBone=%s | MaxDrift=%.2fmm (Vertical=%.2fmm) Worst=%s@LOD%d | Stripped=%d WeightDropped=%d | DeformerDropOff=%s(LOD%d) | Failures=[%s]"),
			*Report.MeshName,
			Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
			Report.NumLods,
			*Report.ReferenceBoneName,
			Report.MaxBoneDriftMm,
			Report.MaxVerticalDriftMm,
			Report.WorstBoneName.IsEmpty() ? TEXT("none") : *Report.WorstBoneName,
			Report.WorstLodIndex,
			Report.StrippedBoneNames.Num(),
			Report.WeightDroppedLodsSummary.Num(),
			Report.bDetectedMeshDeformerLodDropOff ? TEXT("YES") : TEXT("NO"),
			Report.MeshDeformerDropOffLod,
			*FString::Join(Report.FailureCodes, TEXT(", ")));

		return Report;
	}

	FMetaHumanBreastLodFixReport AutoFixMetaHumanBreastLodParity(
		USkeletalMeshComponent* TargetComponent,
		bool bRestorePectoralBonesInLodSettings,
		bool bTransferLod0PectoralSkinWeights,
		bool bClampStockRigLogicLodSyncToLod1,
		float MaxSkinWeightTransferRadiusCm,
		bool bSaveModifiedAssets)
	{
		FMetaHumanBreastLodFixReport Report;
		if (!TargetComponent || !TargetComponent->GetSkeletalMeshAsset())
		{
			Report.SummaryLog = TEXT("[AgentDataOptics — BreastLodFix] FAIL: TargetComponent or SkeletalMesh is null.");
			return Report;
		}

		USkeletalMesh* SkelMesh = TargetComponent->GetSkeletalMeshAsset();
		const FReferenceSkeleton& RefSkel = SkelMesh->GetRefSkeleton();
		const int32 NumLods = SkelMesh->GetLODNum();
		if (NumLods <= 1)
		{
			Report.bSuccess = true;
			Report.SummaryLog = TEXT("[AgentDataOptics — BreastLodFix] NO_OP: SkeletalMesh has <= 1 LOD.");
			return Report;
		}

#if WITH_EDITOR
		const bool bCanMutateMesh = LodParityDetail::CanMutateAssetInMemory(SkelMesh);
		TWeakObjectPtr<USkeletalMeshComponent> WeakTarget(TargetComponent);
#else
		const bool bCanMutateMesh = false;
#endif

		static const FName ProtectedBones[] = {
			FName(TEXT("clavicle_pec_l")),
			FName(TEXT("clavicle_pec_r")),
			FName(TEXT("spine_04_latissimus_l")),
			FName(TEXT("spine_04_latissimus_r"))
		};

#if WITH_EDITOR
		TSet<int32> PectoralBoneIndices;
		for (const FName& B : ProtectedBones)
		{
			const int32 Idx = RefSkel.FindBoneIndex(B);
			if (Idx != INDEX_NONE)
			{
				PectoralBoneIndices.Add(Idx);
			}
		}
#endif

		bool bModifiedMesh = false;

		// 1. Stock-UE-5.9 RigLogic LOD2+ drop guard (run LODSync / ScreenSize clamping before cloning LODSettings so ScreenSizes stay in sync!)
		if (bClampStockRigLogicLodSyncToLod1)
		{
			bool bFoundLodSync = false;
			if (AActor* Owner = TargetComponent->GetOwner())
			{
				// Mirror ULODSyncComponent::InitializeSyncComponents (LODSyncComponent.cpp:74-96):
				// only live UPrimitiveComponents on Owner implementing ILODSyncInterface participate in Drive/Sync.
				TSet<FName> ValidLodSyncCompNames;
				TInlineComponentArray<UPrimitiveComponent*, 16> OwnerPrims(Owner);
				for (UPrimitiveComponent* Prim : OwnerPrims)
				{
					if (IsValid(Prim) && Cast<ILODSyncInterface>(Prim) != nullptr)
					{
						ValidLodSyncCompNames.Add(Prim->GetFName());
					}
				}

				TArray<ULODSyncComponent*> LodSyncComps;
				Owner->GetComponents<ULODSyncComponent>(LodSyncComps);
				for (ULODSyncComponent* LodSync : LodSyncComps)
				{
					if (!LodSync) continue;

					// Only patch a ULODSyncComponent that actively syncs TargetComponent by exact FName match
					// (matching UE 5.9 ULODSyncComponent::InitializeSyncComponents at LODSyncComponent.cpp:76-89).
					FName BodySyncKey = NAME_None;
					for (const FComponentSync& CS : LodSync->ComponentsToSync)
					{
						if (CS.SyncOption != ESyncOption::Disabled && CS.Name == TargetComponent->GetFName() &&
							ValidLodSyncCompNames.Contains(CS.Name))
						{
							BodySyncKey = CS.Name;
							break;
						}
					}
					if (BodySyncKey.IsNone())
					{
						continue;
					}
					bFoundLodSync = true;

					bool bPatchedThisSync = false;
					bool bCalledLodSyncModify = false;
					auto EnsureLodSyncModify = [&]()
					{
						if (!bCalledLodSyncModify)
						{
							LodSync->Modify();
							bCalledLodSyncModify = true;
						}
					};
					bool bSoleBodyDriverNeedsScreenSizeFallback = false;
					bool bBodyIsDrive = false;
					bool bHasOtherDriver = false;
					int32 PromoteCandidateIdx = INDEX_NONE;
					int32 BestPromoteScore = -1;
					for (int32 csIdx = 0; csIdx < LodSync->ComponentsToSync.Num(); ++csIdx)
					{
						const FComponentSync& CS = LodSync->ComponentsToSync[csIdx];
						if (!ValidLodSyncCompNames.Contains(CS.Name))
						{
							continue;
						}
						if (CS.Name == BodySyncKey)
						{
							bBodyIsDrive = (CS.SyncOption == ESyncOption::Drive);
						}
						else if (CS.SyncOption == ESyncOption::Drive)
						{
							bHasOtherDriver = true;
						}
						else if (CS.SyncOption == ESyncOption::Passive)
						{
							// Prefer promoting exact "Face" > exact "Head" > Face-named > any other valid ILODSyncInterface
							// component so accessories like "Headband" never overwrite "Face".
							const FString CSName = CS.Name.ToString();
							int32 Score = 0;
							if (CSName.Equals(TEXT("Face"), ESearchCase::IgnoreCase)) Score = 3;
							else if (CSName.Equals(TEXT("Head"), ESearchCase::IgnoreCase)) Score = 2;
							else if (CSName.Contains(TEXT("Face"), ESearchCase::IgnoreCase)) Score = 1;
							if (Score > BestPromoteScore)
							{
								BestPromoteScore = Score;
								PromoteCandidateIdx = csIdx;
							}
						}
					}

					// UE 5.9 LODSyncComponent.cpp:126-148, 354-362: clamping a sole ESyncOption::Drive component's
					// CustomLODMapping to [0,0,1,1,1,1,1,1] builds InverseMapping=[1,7], causing global LOD thrash
					// (LOD 1 -> LOD 7 -> LOD 2). Only clamp Body's CustomLODMapping when another Drive exists or can be promoted!
					if (bBodyIsDrive && !bHasOtherDriver && PromoteCandidateIdx == INDEX_NONE)
					{
						bSoleBodyDriverNeedsScreenSizeFallback = true;
					}
					else
					{
						FLODMappingData* ExistingMapping = LodSync->CustomLODMapping.Find(BodySyncKey);
						if (ExistingMapping && ExistingMapping->Mapping.Num() > 0)
						{
							for (int32& Elem : ExistingMapping->Mapping)
							{
								if (Elem > 1)
								{
									EnsureLodSyncModify();
									Elem = 1;
									bPatchedThisSync = true;
								}
							}
						}
						else
						{
							EnsureLodSyncModify();
							FLODMappingData NewData;
							const int32 TotalGlobalLods = (LodSync->NumLODs > 0) ? LodSync->NumLODs : FMath::Max(8, NumLods * 2);
							NewData.Mapping.SetNum(TotalGlobalLods);
							for (int32 k = 0; k < TotalGlobalLods; ++k)
							{
								// 2:1 Face:Body pairing clamped cleanly to Body LOD <= 1 ([0,0,1,1,1,1,1,1])
								NewData.Mapping[k] = FMath::Min(1, k / 2);
							}
							LodSync->CustomLODMapping.Add(BodySyncKey, MoveTemp(NewData));
							bPatchedThisSync = true;
						}

						bool bBodyMappingClamped = bPatchedThisSync;
						if (!bBodyMappingClamped && ExistingMapping && ExistingMapping->Mapping.Num() > 2)
						{
							int32 CountOfOne = 0;
							bool bAllLeOne = true;
							for (int32 Elem : ExistingMapping->Mapping)
							{
								if (Elem > 1) { bAllLeOne = false; break; }
								if (Elem == 1) ++CountOfOne;
							}
							bBodyMappingClamped = (bAllLeOne && CountOfOne >= 2);
						}
						if (bBodyMappingClamped && bBodyIsDrive)
						{
							if (!bHasOtherDriver && LodSync->ComponentsToSync.IsValidIndex(PromoteCandidateIdx))
							{
								EnsureLodSyncModify();
								LodSync->ComponentsToSync[PromoteCandidateIdx].SyncOption = ESyncOption::Drive;
								bHasOtherDriver = true;
								bPatchedThisSync = true;
							}
							if (bHasOtherDriver)
							{
								for (FComponentSync& CS : LodSync->ComponentsToSync)
								{
									if (CS.Name == BodySyncKey && CS.SyncOption == ESyncOption::Drive)
									{
										EnsureLodSyncModify();
										CS.SyncOption = ESyncOption::Passive;
										bPatchedThisSync = true;
									}
								}
							}
						}

						if (bPatchedThisSync)
						{
							Report.bPatchedLodSyncMapping = true;
							LodSync->RefreshSyncComponents();
							LodSync->MarkPackageDirty();
						}
					}
					if (bSoleBodyDriverNeedsScreenSizeFallback)
					{
						bFoundLodSync = false; // Fall through to ScreenSize clamping so sole-driver LODSync doesn't thrash
					}
				}
			}

			// For standalone body meshes without a LODSyncComponent, tighten LOD 2+ ScreenSize (Default + PerPlatform)
			// so normal camera distances stay on LOD 0..1 (where stock UE 5.9 RigLogic still drives clavicle_pec_l/r).
			if (!bFoundLodSync && bCanMutateMesh)
			{
				for (int32 LodIdx = 2; LodIdx < NumLods; ++LodIdx)
				{
					if (FSkeletalMeshLODInfo* LodInfo = SkelMesh->GetLODInfo(LodIdx))
					{
						const float TargetScreenSize = 0.002f / static_cast<float>(LodIdx);
						bool bClampedLod = false;
						if (LodInfo->ScreenSize.Default > 0.005f)
						{
							SkelMesh->Modify();
							LodInfo->ScreenSize.Default = TargetScreenSize;
							bClampedLod = true;
						}
#if WITH_EDITORONLY_DATA || WITH_PREVIEW_PPX_DATA
						for (TPair<FName, float>& PlatKV : LodInfo->ScreenSize.PerPlatform)
						{
							if (PlatKV.Value > 0.005f)
							{
								if (!bClampedLod) SkelMesh->Modify();
								PlatKV.Value = TargetScreenSize;
								bClampedLod = true;
							}
						}
#endif
						if (bClampedLod)
						{
							Report.bClampedHigherLodScreenSizes = true;
							bModifiedMesh = true;
						}
					}
				}
			}
		}

		// 2. Remove pectoral / latissimus corrective bones AND their full ancestor chains from BonesToRemove across ALL LODs (0..N-1).
		//    NOTE: Local LODSettings cloning/syncing runs AFTER Step 3 so ReductionSettings neutralized during weight transfer
		//    are never stale inside FreshSettings->LODGroups!
#if WITH_EDITOR
		bool bAnyProtectedRemovedInSettings = false;
#endif
		if (bRestorePectoralBonesInLodSettings && bCanMutateMesh)
		{
			TSet<FName> ProtectedBonesAndAncestors;
			for (const FName& Protected : ProtectedBones)
			{
				ProtectedBonesAndAncestors.Add(Protected);
				int32 CurIdx = RefSkel.FindBoneIndex(Protected);
				int32 Safety = 0;
				while (CurIdx != INDEX_NONE && Safety++ < 1024)
				{
					ProtectedBonesAndAncestors.Add(RefSkel.GetBoneName(CurIdx));
					const int32 ParentIdx = RefSkel.GetParentIndex(CurIdx);
					if (ParentIdx == INDEX_NONE || ParentIdx == CurIdx) break;
					CurIdx = ParentIdx;
				}
			}

			bool bCalledStep2Modify = false;
			for (int32 LodIdx = 0; LodIdx < NumLods; ++LodIdx)
			{
#if WITH_EDITOR
				for (const FName& Protected : ProtectedBones)
				{
					if (LodParityDetail::IsBoneListedInBonesToRemove(SkelMesh, LodIdx, Protected))
					{
						bAnyProtectedRemovedInSettings = true;
						break;
					}
				}
#endif
				if (FSkeletalMeshLODInfo* LodInfo = SkelMesh->GetLODInfo(LodIdx))
				{
					const bool bHasAnyToRemove = LodInfo->BonesToRemove.ContainsByPredicate([&](const FBoneReference& Ref)
					{
						return ProtectedBonesAndAncestors.Contains(Ref.BoneName);
					});
					if (bHasAnyToRemove)
					{
						if (!bCalledStep2Modify)
						{
							SkelMesh->Modify();
							bCalledStep2Modify = true;
						}
						const int32 Removed = LodInfo->BonesToRemove.RemoveAll([&](const FBoneReference& Ref)
						{
							return ProtectedBonesAndAncestors.Contains(Ref.BoneName);
						});
						if (Removed > 0)
						{
							Report.RestoredBonesInLodInfoCount += Removed;
							bModifiedMesh = true;
						}
					}
				}
			}
		}

		// 3. Transfer LOD 0 pectoral skin weights onto LOD 1..N-1 FMeshDescription vertices
		//    Matches against ALL LOD 0 vertices (spatial hash + normal alignment) and transfers ONLY when the
		//    true nearest LOD 0 vertex carries pectoral/latissimus weight — preventing arm/armpit/ribcage webbing!
#if WITH_EDITOR
		bool bAnyReductionNeutralized = false;
		if (bTransferLod0PectoralSkinWeights && bCanMutateMesh && !PectoralBoneIndices.IsEmpty() && SkelMesh->HasMeshDescription(0))
		{
			const FMeshDescription* Lod0MD = SkelMesh->GetMeshDescription(0);
			if (Lod0MD)
			{
				FStaticMeshConstAttributes Lod0StaticAttrs(*Lod0MD);
				FSkeletalMeshConstAttributes Lod0SkelAttrs(*Lod0MD);
				TVertexAttributesConstRef<FVector3f> Lod0Pos = Lod0StaticAttrs.GetVertexPositions();
				TVertexInstanceAttributesConstRef<FVector3f> Lod0InstNorm = Lod0StaticAttrs.GetVertexInstanceNormals();
				FSkinWeightsVertexAttributesConstRef Lod0VSW = Lod0SkelAttrs.GetVertexSkinWeights();

				struct FLod0SourceVert
				{
					FVector Pos;
					FVector Normal;
					bool bHasPec = false;
					UE::AnimationCore::FBoneWeights Weights;
				};

				auto ComputeVertexAvgNormal = [](const FMeshDescription& MD, const TVertexInstanceAttributesConstRef<FVector3f>& InstNorm, FVertexID VID) -> FVector
				{
					if (!InstNorm.IsValid()) return FVector::ZeroVector;
					FVector Sum = FVector::ZeroVector;
					for (const FVertexInstanceID InstID : MD.GetVertexVertexInstanceIDs(VID))
					{
						Sum += FVector(InstNorm[InstID]);
					}
					return Sum.GetSafeNormal();
				};

				TMap<int32, uint8> ProtectedBoneToBit;
				for (int32 pIdx = 0; pIdx < UE_ARRAY_COUNT(ProtectedBones); ++pIdx)
				{
					const int32 BIdx = RefSkel.FindBoneIndex(ProtectedBones[pIdx]);
					if (BIdx != INDEX_NONE)
					{
						ProtectedBoneToBit.Add(BIdx, static_cast<uint8>(1u << pIdx));
					}
				}

				TArray<FLod0SourceVert> AllLod0Verts;
				TArray<uint8> AllLod0ProtectedMasks;
				FBox PecBounds(ForceInit);
				bool bAnyLod0Pec = false;

				if (Lod0Pos.IsValid() && Lod0VSW.IsValid())
				{
					AllLod0Verts.Reserve(Lod0MD->Vertices().Num());
					AllLod0ProtectedMasks.Reserve(Lod0MD->Vertices().Num());
					for (const FVertexID VID : Lod0MD->Vertices().GetElementIDs())
					{
						const FVector P(Lod0Pos[VID]);
						if (P.ContainsNaN()) continue;

						TArray<UE::AnimationCore::FBoneWeight> CopiedWeights;
						uint8 ProtMask = 0u;
						for (const UE::AnimationCore::FBoneWeight& BW : Lod0VSW.Get(VID))
						{
							if (BW.GetWeight() > 0.0f)
							{
								CopiedWeights.Add(BW);
							}
							if (BW.GetWeight() > 0.01f)
							{
								if (const uint8* Bit = ProtectedBoneToBit.Find(BW.GetBoneIndex()))
								{
									ProtMask |= *Bit;
								}
							}
						}
						if (CopiedWeights.Num() == 0) continue;

						FLod0SourceVert Src;
						Src.Pos = P;
						Src.Normal = ComputeVertexAvgNormal(*Lod0MD, Lod0InstNorm, VID);
						if (ProtMask != 0u)
						{
							Src.Weights = UE::AnimationCore::FBoneWeights::Create(CopiedWeights);
							ProtMask = 0u;
							for (const UE::AnimationCore::FBoneWeight& NormalizedBW : Src.Weights)
							{
								if (NormalizedBW.GetWeight() > 0.01f)
								{
									if (const uint8* Bit = ProtectedBoneToBit.Find(NormalizedBW.GetBoneIndex()))
									{
										ProtMask |= *Bit;
									}
								}
							}
						}
						Src.bHasPec = (ProtMask != 0u);
						if (Src.bHasPec)
						{
							PecBounds += P;
							bAnyLod0Pec = true;
						}
						AllLod0Verts.Add(MoveTemp(Src));
						AllLod0ProtectedMasks.Add(ProtMask);
					}
				}

				if (bAnyLod0Pec && AllLod0Verts.Num() > 0)
				{
					const double MaxDistCm = static_cast<double>(FMath::Max(0.25f, MaxSkinWeightTransferRadiusCm));
					const double MaxDistSq = FMath::Square(MaxDistCm);
					const double CellSize = FMath::Max(MaxDistCm, 1.0);
					const double InvCell = 1.0 / CellSize;
					PecBounds = PecBounds.ExpandBy(MaxDistCm + 0.5);

					// Index ALL LOD 0 vertices inside the expanded PecBounds so non-pectoral arm/armpit/torso vertices
					// compete honestly against pectoral vertices in nearest-neighbor lookup!
					TMap<FIntVector, TArray<int32, TInlineAllocator<8>>> Lod0Grid;
					for (int32 i = 0; i < AllLod0Verts.Num(); ++i)
					{
						const FVector& P = AllLod0Verts[i].Pos;
						if (!PecBounds.IsInsideOrOn(P)) continue;
						const FIntVector C(
							FMath::FloorToInt(P.X * InvCell),
							FMath::FloorToInt(P.Y * InvCell),
							FMath::FloorToInt(P.Z * InvCell));
						Lod0Grid.FindOrAdd(C).Add(i);
					}

					for (int32 LodIdx = 1; LodIdx < NumLods; ++LodIdx)
					{
						if (!SkelMesh->HasMeshDescription(LodIdx)) continue;
						// Guard against transferring weights for bones that remain stripped by BonesToRemove when
						// bRestorePectoralBonesInLodSettings == false (otherwise PostEditChange()/Build() immediately
						// strips them back out while reporting a false-positive bSuccess = true!).
						uint8 SurvivingMask = 0u;
						for (int32 pIdx = 0; pIdx < UE_ARRAY_COUNT(ProtectedBones); ++pIdx)
						{
							const int32 BIdx = RefSkel.FindBoneIndex(ProtectedBones[pIdx]);
							if (BIdx != INDEX_NONE &&
								(bRestorePectoralBonesInLodSettings || !LodParityDetail::IsBoneListedInBonesToRemove(SkelMesh, LodIdx, ProtectedBones[pIdx])))
							{
								SurvivingMask |= static_cast<uint8>(1u << pIdx);
							}
						}
						if (SurvivingMask == 0u)
						{
							continue;
						}
						FMeshDescription* LodMD = SkelMesh->GetMeshDescription(LodIdx);
						if (!LodMD) continue;

						FStaticMeshConstAttributes LodStaticAttrs(*LodMD);
						FSkeletalMeshAttributes LodSkelAttrs(*LodMD);
						TVertexAttributesConstRef<FVector3f> LodPos = LodStaticAttrs.GetVertexPositions();
						TVertexInstanceAttributesConstRef<FVector3f> LodInstNorm = LodStaticAttrs.GetVertexInstanceNormals();
						FSkinWeightsVertexAttributesRef LodVSW = LodSkelAttrs.GetVertexSkinWeights();
						if (!LodPos.IsValid() || !LodVSW.IsValid()) continue;

						int32 UpdatedThisLod = 0;
						bool bCalledLodModify = false;
						for (const FVertexID VID : LodMD->Vertices().GetElementIDs())
						{
							const FVector P(LodPos[VID]);
							if (P.ContainsNaN() || !PecBounds.IsInsideOrOn(P)) continue;

							// Record which surviving protected bones VID already carries (> 0.01 weight) so clean
							// latissimus-only vertices stay 100% idempotent while vertices missing clavicle_pec_l/r get fixed.
							uint8 ExistingMask = 0u;
							for (const UE::AnimationCore::FBoneWeight& BW : LodVSW.Get(VID))
							{
								if (BW.GetWeight() > 0.01f)
								{
									if (const uint8* Bit = ProtectedBoneToBit.Find(BW.GetBoneIndex()))
									{
										ExistingMask |= *Bit;
									}
								}
							}
							if ((ExistingMask & SurvivingMask) == SurvivingMask) continue;

							const FVector TargetNorm = ComputeVertexAvgNormal(*LodMD, LodInstNorm, VID);
							const bool bUseNormFilter = !TargetNorm.IsNearlyZero();
							const FIntVector Base(
								FMath::FloorToInt(P.X * InvCell),
								FMath::FloorToInt(P.Y * InvCell),
								FMath::FloorToInt(P.Z * InvCell));

							double BestD2 = MaxDistSq;
							int32 BestSrcIdx = INDEX_NONE;
							for (int32 dz = -1; dz <= 1; ++dz)
							{
								for (int32 dy = -1; dy <= 1; ++dy)
								{
									for (int32 dx = -1; dx <= 1; ++dx)
									{
										if (const auto* Bucket = Lod0Grid.Find(Base + FIntVector(dx, dy, dz)))
										{
											for (int32 s : *Bucket)
											{
												const FLod0SourceVert& Cand = AllLod0Verts[s];
												const double D2 = FVector::DistSquared(P, Cand.Pos);
												if (D2 > BestD2) continue;
												if (bUseNormFilter && !Cand.Normal.IsNearlyZero() && FVector::DotProduct(TargetNorm, Cand.Normal) < 0.35)
												{
													continue;
												}
												BestD2 = D2;
												BestSrcIdx = s;
											}
										}
									}
								}
							}
							if (BestSrcIdx != INDEX_NONE && AllLod0Verts[BestSrcIdx].bHasPec)
							{
								const uint8 SrcSurvivingMask = static_cast<uint8>(AllLod0ProtectedMasks[BestSrcIdx] & SurvivingMask);
								const uint8 ExistingSurvivingMask = static_cast<uint8>(ExistingMask & SurvivingMask);
								const uint8 MissingSurvivingMask = static_cast<uint8>(SrcSurvivingMask & ~ExistingSurvivingMask);
								const bool bPreservesExistingProtected = ((ExistingSurvivingMask & ~SrcSurvivingMask) == 0u);
								if (MissingSurvivingMask != 0u && bPreservesExistingProtected)
								{
									if (!bCalledLodModify)
									{
										SkelMesh->Modify();
										SkelMesh->ModifyMeshDescription(LodIdx);
										bCalledLodModify = true;
									}
									LodVSW.Set(VID, AllLod0Verts[BestSrcIdx].Weights);
									++UpdatedThisLod;
								}
							}
						}

						if (UpdatedThisLod > 0)
						{
							if (LodParityDetail::NeutralizeLodAutoReductionIfActive(SkelMesh, LodIdx))
							{
								bAnyReductionNeutralized = true;
							}
							USkeletalMesh::FCommitMeshDescriptionParams PreserveMetadataCommitParams;
							PreserveMetadataCommitParams.bUpdateMorphTargets = false;
							PreserveMetadataCommitParams.bUpdateSkinWeightProfiles = false;
							PreserveMetadataCommitParams.bUpdateVertexAttributes = false;
							PreserveMetadataCommitParams.bUpdateVertexColors = false;
							SkelMesh->CommitMeshDescription(LodIdx, PreserveMetadataCommitParams);
							++Report.TransferredSkinWeightLodCount;
							Report.TransferredSkinWeightVertexCount += UpdatedThisLod;
							bModifiedMesh = true;
						}
					}
				}
			}
		}

		// 4. Clone/sync a mesh-local USkeletalMeshLODSettings subobject AFTER Step 3 so cleaned BonesToRemove,
		//    clamped ScreenSize thresholds, AND neutralized ReductionSettings are all captured cleanly without
		//    mutating shared /MetaHumanCharacter/ or /Engine/ LODSettings templates.
		if (bCanMutateMesh && SkelMesh->GetLODSettings() != nullptr)
		{
			if (bAnyProtectedRemovedInSettings || Report.RestoredBonesInLodInfoCount > 0 || Report.bClampedHigherLodScreenSizes || bAnyReductionNeutralized)
			{
				TArray<TObjectPtr<UAnimSequence>> SavedBakePoses;
				TArray<TObjectPtr<UAnimSequence>> SavedBakePoseOverrides;
				SavedBakePoses.SetNum(NumLods);
				SavedBakePoseOverrides.SetNum(NumLods);
				for (int32 LodIdx = 0; LodIdx < NumLods; ++LodIdx)
				{
					if (const FSkeletalMeshLODInfo* LI = SkelMesh->GetLODInfo(LodIdx))
					{
						SavedBakePoses[LodIdx] = LI->BakePose;
						SavedBakePoseOverrides[LodIdx] = LI->BakePoseOverride;
					}
				}

				SkelMesh->Modify();
				const FName LocalName = MakeUniqueObjectName(SkelMesh, USkeletalMeshLODSettings::StaticClass(), FName(*(SkelMesh->GetName() + TEXT("_LODSettings_ADOPecParity"))));
				USkeletalMeshLODSettings* FreshSettings = NewObject<USkeletalMeshLODSettings>(SkelMesh, LocalName, RF_Transactional);
				if (FreshSettings)
				{
					FreshSettings->Modify();
					static_cast<LodParityDetail::FSkeletalMeshLODSettingsProtectedAccessor*>(FreshSettings)->PopulateFromMeshSafe(SkelMesh);
					SkelMesh->SetLODSettings(FreshSettings);
					for (int32 LodIdx = 0; LodIdx < NumLods; ++LodIdx)
					{
						if (FSkeletalMeshLODInfo* LI = SkelMesh->GetLODInfo(LodIdx))
						{
							LI->BakePose = SavedBakePoses[LodIdx];
							LI->BakePoseOverride = SavedBakePoseOverrides[LodIdx];
						}
					}
					Report.bClonedLocalLodSettings = true;
					bModifiedMesh = true;
				}
			}
		}
#endif // WITH_EDITOR

		bool bSaveFailed = false;
#if WITH_EDITOR
		if (bModifiedMesh)
		{
			TArray<LodParityDetail::FExternalMorphTargetBackup> MorphBackups;
			LodParityDetail::SnapshotExternalMorphTargets(SkelMesh, MorphBackups);
			SkelMesh->PostEditChange();
			SkelMesh->MarkPackageDirty();
			// Finish async SkeletalMesh compilation before recreating component render state so
			// CreateRenderState_Concurrent does not re-enter and trip check(!bRenderStateCreated).
			FSkinnedAssetCompilingManager::Get().FinishCompilation(TArray<USkinnedAsset*>{ SkelMesh });
			LodParityDetail::RestoreMissingExternalMorphTargets(SkelMesh, MorphBackups);
			if (USkeletalMeshComponent* LiveTarget = WeakTarget.Get(); IsValid(LiveTarget))
			{
				LiveTarget->MarkRenderStateDirty();
				if (LiveTarget->IsRegistered())
				{
					LiveTarget->RecreateRenderState_Concurrent();
				}
				LiveTarget->RefreshBoneTransforms();
			}
			FlushRenderingCommands();

			if (bSaveModifiedAssets && LodParityDetail::CanSaveAssetToDisk(SkelMesh))
			{
				if (!LodParityDetail::SaveAssetPackage(SkelMesh))
				{
					bSaveFailed = true;
				}
			}
		}
#else
		(void)bModifiedMesh;
#endif // WITH_EDITOR

		const bool bDidAnyFix = (Report.RestoredBonesInLodInfoCount > 0 || Report.bClonedLocalLodSettings ||
			Report.TransferredSkinWeightVertexCount > 0 || Report.bPatchedLodSyncMapping || Report.bClampedHigherLodScreenSizes);
		Report.bSuccess = bDidAnyFix && !bSaveFailed;
		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — BreastLodFix] %s (%s) | ClonedLODSettings=%s RestoredBones=%d TransferredWeightLODs=%d (%d verts) | PatchedLODSync=%s ClampedScreenSize=%s | StockRigLogicMaxLOD=%d%s"),
			*SkelMesh->GetName(),
			Report.bSuccess ? TEXT("OK") : (bSaveFailed ? TEXT("SAVE_FAILED") : TEXT("NO_OP")),
			Report.bClonedLocalLodSettings ? TEXT("YES") : TEXT("NO"),
			Report.RestoredBonesInLodInfoCount,
			Report.TransferredSkinWeightLodCount,
			Report.TransferredSkinWeightVertexCount,
			Report.bPatchedLodSyncMapping ? TEXT("YES") : TEXT("NO"),
			Report.bClampedHigherLodScreenSizes ? TEXT("YES") : TEXT("NO"),
			Report.RecommendedMaxStockRigLogicLod,
			bSaveFailed ? TEXT(" | SAVE_FAILED") : TEXT(""));
		return Report;
	}
}

#endif // ADO_WITH_LOD_POSE_PARITY

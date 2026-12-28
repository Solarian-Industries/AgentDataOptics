// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "ADO/ADO_SeamDiff.h"

#if ADO_WITH_SEAM_DIFF

#include "ADO/ADO_OptionalBackends.h"
#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "Animation/AnimClassInterface.h"
#include "Animation/AnimInstance.h"
#include "Animation/MorphTarget.h"
#include "AnimationRuntime.h"
#include "BoneWeights.h"
#include "Components/LODSyncComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkinnedAssetCommon.h"
#include "Engine/SubsurfaceProfile.h"
#include "Engine/Texture.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Materials/MaterialInstance.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "MeshDescription.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "RenderingThread.h"
#include "SkeletalMeshAttributes.h"
#include "StaticMeshAttributes.h"
#include "UObject/GCObjectScopeGuard.h"
#if WITH_EDITOR
#include "AssetCompilingManager.h"
#include "ComponentReregisterContext.h"
#include "SkinnedAssetCompiler.h"
#include "TextureCompiler.h"
#include "UObject/SavePackage.h"
#include "UObject/UObjectIterator.h"
#endif

namespace ADO_NS
{
	namespace SeamDiffInternal
	{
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
			if (!Pkg->GetName().StartsWith(TEXT("/Game/"))) return false;
			FString Filename;
			if (!FPackageName::TryConvertLongPackageNameToFilename(Pkg->GetName(), Filename, FPackageName::GetAssetPackageExtension()))
			{
				return false;
			}
			FString NormFile = FPaths::ConvertRelativePathToFull(Filename);
			FPaths::NormalizeFilename(NormFile);
			FString NormEngineDir = FPaths::ConvertRelativePathToFull(FPaths::EngineDir());
			FPaths::NormalizeFilename(NormEngineDir);
			return !NormFile.StartsWith(NormEngineDir, ESearchCase::IgnoreCase);
		}
#endif // WITH_EDITOR

		static int32 GetRawForcedLodModel(const USkinnedMeshComponent* Comp)
		{
			if (!Comp) return 0;
			PRAGMA_DISABLE_DEPRECATION_WARNINGS
			return Comp->ForcedLodModel;
			PRAGMA_ENABLE_DEPRECATION_WARNINGS
		}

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
				RefreshFollowerComponents();
			}
#endif
		};

		struct FMaterialInstanceProtectedAccessor : public UMaterialInstance
		{
			static void ReinitRuntimeResources(UMaterialInstance* MI)
			{
				if (MI)
				{
					// Propagates SubsurfaceProfileRT and re-caches GPU uniform expressions in -game and !WITH_EDITOR builds
					// without touching EditorOnlyData (UE 5.9 MaterialInstance.cpp:1075-1116).
					static_cast<FMaterialInstanceProtectedAccessor*>(MI)->InitResources();
				}
			}
		};

#if WITH_EDITOR
		struct FExternalMorphTargetBackup
		{
			FName Name;
			TWeakObjectPtr<UMorphTarget> OrigObject;
			TArray<FMorphTargetLODModel> LodModels;
			TArray<uint32> PreLodBaseVertCounts;
		};

		// UE 5.9 MorphTarget.cpp:620-713 (FFinishBuildMorphTargetData::ApplyEditorData) unconditionally empties
		// USkeletalMesh::MorphTargets and marks any UMorphTarget not stored inside FMeshDescription as Garbage
		// during PostEditChange() -> FinishBuildInternal(), even when CommitMeshDescription receives bUpdateMorphTargets=false.
		// Snapshot external/procedural UMorphTargets before PostEditChange() and restore any dropped topology-compatible morphs after FinishCompilation().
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
						// Reject restore for any LOD whose render vertex count shifted during rebuild (e.g. normal splits)
						// so pre-rebuild SourceIdx indices can never map to shifted vertices and create spikes!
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
							// Rebuild SectionIndices against post-rebuild RenderSections (matches MorphTarget.cpp:521-534)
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
						// Reset CPU morph render buffers before InitResources() because ReleaseResources() only
						// clears bRHIInitialized (leaving bResourcesInitialized=true), which otherwise skips
						// InitMorphResources() and crashes check(index < BatchesPerMorph.Num()) on mixed morph meshes!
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

		static void NeutralizeLodAutoReductionIfActive(USkeletalMesh* SkelMesh, int32 LodIdx)
		{
			if (!SkelMesh || LodIdx < 0 || !SkelMesh->IsReductionActive(LodIdx)) return;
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
			}
		}
#endif // WITH_EDITOR

		static void TokenizeMaterialIdentifier(const FString& InName, TArray<FString, TInlineAllocator<12>>& OutTokens)
		{
			OutTokens.Reset();
			const int32 Len = InName.Len();
			int32 TokStart = INDEX_NONE;
			for (int32 i = 0; i <= Len; ++i)
			{
				const bool bIsAlpha = (i < Len) && FChar::IsAlpha(InName[i]);
				const bool bCamelSplit = bIsAlpha && TokStart != INDEX_NONE && i > TokStart &&
					FChar::IsUpper(InName[i]) && FChar::IsLower(InName[i - 1]);
				if (!bIsAlpha || bCamelSplit)
				{
					if (TokStart != INDEX_NONE && i > TokStart)
					{
						OutTokens.Add(InName.Mid(TokStart, i - TokStart).ToLower());
					}
					TokStart = bIsAlpha ? i : INDEX_NONE;
				}
				else if (TokStart == INDEX_NONE)
				{
					TokStart = i;
				}
			}
		}

		static bool IsSkinMaterialSlotName(const FString& SlotOrMatName)
		{
			const FString Lower = SlotOrMatName.ToLower();
			if (Lower.Contains(TEXT("teeth")) || Lower.Contains(TEXT("lash")) ||
				Lower.Contains(TEXT("saliva")) || Lower.Contains(TEXT("hair")) ||
				Lower.Contains(TEXT("cartilage")) || Lower.Contains(TEXT("lacrimal")) ||
				Lower.Contains(TEXT("mouth")) || Lower.Contains(TEXT("underwear")) ||
				Lower.Contains(TEXT("cloth")) || Lower.Contains(TEXT("shirt")) ||
				Lower.Contains(TEXT("dress")) || Lower.Contains(TEXT("pants")) ||
				Lower.Contains(TEXT("jacket")) || Lower.Contains(TEXT("shoe")) ||
				Lower.Contains(TEXT("boot")) || Lower.Contains(TEXT("glove")))
			{
				return false;
			}

			// Match short/ambiguous exclusions strictly on CamelCase/identifier tokens so character/skin names
			// like MI_Brown_Skin, MI_Skye_Head, MI_Cheyenne_Body, or MI_Snail_Skin are never misclassified.
			TArray<FString, TInlineAllocator<12>> Tokens;
			TokenizeMaterialIdentifier(SlotOrMatName, Tokens);
			for (const FString& Tok : Tokens)
			{
				if (Tok == TEXT("eye") || Tok == TEXT("eyes") ||
					Tok == TEXT("eyeball") || Tok == TEXT("eyeballs") ||
					Tok == TEXT("eyelash") || Tok == TEXT("eyelashes") ||
					Tok == TEXT("eyelid") || Tok == TEXT("eyelids") ||
					Tok == TEXT("eyeleft") || Tok == TEXT("eyeright") ||
					Tok == TEXT("eyeedge") || Tok == TEXT("eyeshell") ||
					Tok == TEXT("eyeocclusion") || Tok == TEXT("eyerefractive") ||
					Tok == TEXT("brow") || Tok == TEXT("brows") ||
					Tok == TEXT("eyebrow") || Tok == TEXT("eyebrows") ||
					Tok == TEXT("hide") || Tok == TEXT("hidden") ||
					Tok == TEXT("nail") || Tok == TEXT("nails") ||
					Tok == TEXT("fingernail") || Tok == TEXT("fingernails") ||
					Tok == TEXT("toenail") || Tok == TEXT("toenails") ||
					Tok == TEXT("shell") || Tok == TEXT("shells"))
				{
					return false;
				}
			}
			return true;
		}

#if WITH_EDITOR
		static UMaterialInstanceConstant* ResolveEditableSkinMic(UMaterialInterface* Mat)
		{
			UMaterialInterface* Cur = Mat;
			while (Cur)
			{
				if (UMaterialInstanceConstant* Mic = Cast<UMaterialInstanceConstant>(Cur))
				{
					return CanMutateAssetInMemory(Mic) ? Mic : nullptr;
				}
				if (UMaterialInstanceDynamic* Mid = Cast<UMaterialInstanceDynamic>(Cur))
				{
					Cur = Mid->Parent;
				}
				else
				{
					break;
				}
			}
			return nullptr;
		}
#endif // WITH_EDITOR
		static float QuantileSorted(const TArray<float>& Sorted, float Q)
		{
			if (Sorted.Num() == 0) return 0.0f;
			const int32 Idx = FMath::Clamp(FMath::FloorToInt(Q * static_cast<float>(Sorted.Num() - 1)), 0, Sorted.Num() - 1);
			return Sorted[Idx];
		}

		// Collects vertices belonging to open geometric boundaries (welded edge use == 1, welding <= 0.15 mm UV splits).
		static void ExtractOpenBoundaryVertices(
			const FActualGpuMeshReadbackData& Mesh,
			TArray<int32>& OutBoundaryVerts)
		{
			OutBoundaryVerts.Reset();
			const int32 NumV = Mesh.WorldPositions.Num();
			if (NumV == 0 || Mesh.Indices.Num() < 3) return;

			// 27-neighbor distance welding at 0.15 mm (0.015 cm) via LWC-safe FInt64Vector shared primitive
			constexpr double WeldTolCm = 0.015;
			TBitArray<> ValidMaskBits;
			const TBitArray<>* ValidMaskPtr = nullptr;
			if (Mesh.ValidSectionVertexMask.Num() == NumV)
			{
				ValidMaskBits.Init(true, NumV);
				for (int32 v = 0; v < NumV; ++v)
				{
					ValidMaskBits[v] = Mesh.ValidSectionVertexMask[v];
				}
				ValidMaskPtr = &ValidMaskBits;
			}
			TArray<FVector> WeldPositions;
			TArray<int32> VertToWeld;
			BuildWeldedVertexClusters27(Mesh.WorldPositions, ValidMaskPtr, WeldTolCm, VertToWeld, WeldPositions);

			TMap<uint64, int32> EdgeCounts;
			EdgeCounts.Reserve(Mesh.Indices.Num());
			auto AddEdge = [&](int32 W0, int32 W1)
			{
				if (W0 == INDEX_NONE || W1 == INDEX_NONE || W0 == W1) return;
				const uint32 Lo = static_cast<uint32>(FMath::Min(W0, W1));
				const uint32 Hi = static_cast<uint32>(FMath::Max(W0, W1));
				const uint64 Key = (static_cast<uint64>(Lo) << 32) | static_cast<uint64>(Hi);
				EdgeCounts.FindOrAdd(Key) += 1;
			};

			for (int32 t = 0; t + 2 < Mesh.Indices.Num(); t += 3)
			{
				const int32 I0 = static_cast<int32>(Mesh.Indices[t]);
				const int32 I1 = static_cast<int32>(Mesh.Indices[t + 1]);
				const int32 I2 = static_cast<int32>(Mesh.Indices[t + 2]);
				if (!VertToWeld.IsValidIndex(I0) || !VertToWeld.IsValidIndex(I1) || !VertToWeld.IsValidIndex(I2)) continue;
				AddEdge(VertToWeld[I0], VertToWeld[I1]);
				AddEdge(VertToWeld[I1], VertToWeld[I2]);
				AddEdge(VertToWeld[I2], VertToWeld[I0]);
			}

			TSet<int32> BoundaryWeldIds;
			for (const auto& KV : EdgeCounts)
			{
				if (KV.Value == 1)
				{
					BoundaryWeldIds.Add(static_cast<int32>(KV.Key >> 32));
					BoundaryWeldIds.Add(static_cast<int32>(KV.Key & 0xFFFFFFFFu));
				}
			}

			if (BoundaryWeldIds.Num() == 0) return;

			for (int32 v = 0; v < NumV; ++v)
			{
				if (VertToWeld[v] != INDEX_NONE && BoundaryWeldIds.Contains(VertToWeld[v]))
				{
					OutBoundaryVerts.Add(v);
				}
			}
		}

		struct FPairedSeamAudit
		{
			int32 PairedCount = 0;
			float GapP50Mm = 0.0f;
			float GapP95Mm = 0.0f;
			float GapMaxMm = 0.0f;
			float NormP50Deg = 0.0f;
			float NormP95Deg = 0.0f;
			float NormMaxDeg = 0.0f;
			float TanP95Deg = 0.0f;
			FBox SeamBounds = FBox(ForceInit);
			FVector WorstGapWorld = FVector::ZeroVector;
		};

		static FPairedSeamAudit AuditPairedSeamGeometry(
			const FActualGpuMeshReadbackData& MeshA,
			const FActualGpuMeshReadbackData& MeshB,
			float MaxSearchMm)
		{
			FPairedSeamAudit Out;
			const double MaxSearchCm = static_cast<double>(FMath::Clamp(MaxSearchMm, 2.0f, 120.0f)) * 0.1;
			const double MaxSearchSq = MaxSearchCm * MaxSearchCm;

			TArray<int32> CandA, CandB;
			ExtractOpenBoundaryVertices(MeshA, CandA);
			ExtractOpenBoundaryVertices(MeshB, CandB);

			// Fallback for closed synthetic test meshes with zero open boundaries: use all valid vertices near overlapping AABB
			if (CandA.Num() == 0 || CandB.Num() == 0)
			{
				FBox BoxA(ForceInit), BoxB(ForceInit);
				for (int32 v = 0; v < MeshA.WorldPositions.Num(); ++v)
				{
					if (!MeshA.ValidSectionVertexMask.IsValidIndex(v) || MeshA.ValidSectionVertexMask[v]) BoxA += MeshA.WorldPositions[v];
				}
				for (int32 v = 0; v < MeshB.WorldPositions.Num(); ++v)
				{
					if (!MeshB.ValidSectionVertexMask.IsValidIndex(v) || MeshB.ValidSectionVertexMask[v]) BoxB += MeshB.WorldPositions[v];
				}
				const FBox OverlapBox = BoxA.ExpandBy(MaxSearchCm).Overlap(BoxB.ExpandBy(MaxSearchCm));
				if (OverlapBox.IsValid)
				{
					if (CandA.Num() == 0)
					{
						for (int32 v = 0; v < MeshA.WorldPositions.Num(); ++v)
						{
							if ((!MeshA.ValidSectionVertexMask.IsValidIndex(v) || MeshA.ValidSectionVertexMask[v]) && OverlapBox.IsInsideOrOn(MeshA.WorldPositions[v]))
							{
								CandA.Add(v);
							}
						}
					}
					if (CandB.Num() == 0)
					{
						for (int32 v = 0; v < MeshB.WorldPositions.Num(); ++v)
						{
							if ((!MeshB.ValidSectionVertexMask.IsValidIndex(v) || MeshB.ValidSectionVertexMask[v]) && OverlapBox.IsInsideOrOn(MeshB.WorldPositions[v]))
							{
								CandB.Add(v);
							}
						}
					}
				}
			}

			if (CandA.Num() == 0 || CandB.Num() == 0) return Out;

			// LWC-safe origin-shifted 64-bit spatial hash at cell size = MaxSearchCm so O(N) lookup stays instant on 80k-vert MetaHumans
			const double CellSize = FMath::Max(MaxSearchCm, 0.5);
			const double InvCell = 1.0 / CellSize;
			const FVector GridOrigin = MeshB.WorldPositions[CandB[0]];
			auto ToGridCell64 = [&](const FVector& Pt) -> FInt64Vector
			{
				const FVector Rel = Pt - GridOrigin;
				return FInt64Vector(
					FMath::FloorToInt64(Rel.X * InvCell),
					FMath::FloorToInt64(Rel.Y * InvCell),
					FMath::FloorToInt64(Rel.Z * InvCell));
			};
			TMap<FInt64Vector, TArray<int32>> GridB;
			GridB.Reserve(CandB.Num());
			for (int32 vb : CandB)
			{
				GridB.FindOrAdd(ToGridCell64(MeshB.WorldPositions[vb])).Add(vb);
			}

			TArray<float> GapsMm;
			TArray<float> NormDegs;
			TArray<float> TanDegs;
			GapsMm.Reserve(CandA.Num());
			NormDegs.Reserve(CandA.Num());
			TanDegs.Reserve(CandA.Num());

			const bool bHaveTangents = (MeshA.WorldTangents.Num() == MeshA.WorldPositions.Num())
				&& (MeshB.WorldTangents.Num() == MeshB.WorldPositions.Num());
			const bool bHaveBinormalSigns = (MeshA.WorldBinormalSigns.Num() == MeshA.WorldPositions.Num())
				&& (MeshB.WorldBinormalSigns.Num() == MeshB.WorldPositions.Num());
			constexpr double CoLocatedTieTolSq = 0.015 * 0.015; // 0.15 mm UV-seam split tie-breaker

			auto ComputeAlignmentScore = [&](int32 va, int32 vb) -> double
			{
				double Score = 0.0;
				if (bHaveBinormalSigns)
				{
					Score += ((MeshA.WorldBinormalSigns[va] * MeshB.WorldBinormalSigns[vb]) >= 0.0f) ? 4.0 : -4.0;
				}
				if (bHaveTangents)
				{
					const FVector TA = MeshA.WorldTangents[va].GetSafeNormal();
					const FVector TB = MeshB.WorldTangents[vb].GetSafeNormal();
					if (!TA.IsNearlyZero() && !TB.IsNearlyZero())
					{
						Score += 2.0 * FVector::DotProduct(TA, TB);
					}
				}
				if (MeshA.WorldNormals.IsValidIndex(va) && MeshB.WorldNormals.IsValidIndex(vb))
				{
					const FVector NA = MeshA.WorldNormals[va].GetSafeNormal();
					const FVector NB = MeshB.WorldNormals[vb].GetSafeNormal();
					if (!NA.IsNearlyZero() && !NB.IsNearlyZero())
					{
						Score += FVector::DotProduct(NA, NB);
					}
				}
				return Score;
			};

			for (int32 va : CandA)
			{
				const FVector& PA = MeshA.WorldPositions[va];
				const FInt64Vector BaseC = ToGridCell64(PA);

				double BestDistSq = MaxSearchSq;
				int32 BestVB = INDEX_NONE;
				double BestAlign = -1.0e9;
				for (int64 dz = -1; dz <= 1; ++dz)
				{
					for (int64 dy = -1; dy <= 1; ++dy)
					{
						for (int64 dx = -1; dx <= 1; ++dx)
						{
							if (const TArray<int32>* Bucket = GridB.Find(FInt64Vector(BaseC.X + dx, BaseC.Y + dy, BaseC.Z + dz)))
							{
								for (int32 vb : *Bucket)
								{
									const double D2 = FVector::DistSquared(PA, MeshB.WorldPositions[vb]);
									if (D2 > MaxSearchSq) continue;
									if (BestVB == INDEX_NONE)
									{
										BestDistSq = D2;
										BestVB = vb;
										BestAlign = ComputeAlignmentScore(va, vb);
									}
									else if (FVector::DistSquared(MeshB.WorldPositions[vb], MeshB.WorldPositions[BestVB]) <= CoLocatedTieTolSq)
									{
										// Co-located UV-split seam vertices on MeshB (even when seam gap > 0.15 mm):
										// pair matching UV side by best tangent/binormal/normal alignment.
										const double Align = ComputeAlignmentScore(va, vb);
										if (Align > BestAlign + 1.0e-4 || (FMath::Abs(Align - BestAlign) <= 1.0e-4 && D2 < BestDistSq))
										{
											BestDistSq = D2;
											BestVB = vb;
											BestAlign = Align;
										}
									}
									else if (D2 < BestDistSq)
									{
										BestDistSq = D2;
										BestVB = vb;
										BestAlign = ComputeAlignmentScore(va, vb);
									}
								}
							}
						}
					}
				}

				if (BestVB == INDEX_NONE) continue;

				const float GapMm = static_cast<float>(FMath::Sqrt(BestDistSq) * 10.0);
				GapsMm.Add(GapMm);
				Out.SeamBounds += PA;
				Out.SeamBounds += MeshB.WorldPositions[BestVB];
				if (GapMm >= Out.GapMaxMm)
				{
					Out.GapMaxMm = GapMm;
					Out.WorstGapWorld = 0.5 * (PA + MeshB.WorldPositions[BestVB]);
				}

				const FVector NA = MeshA.WorldNormals.IsValidIndex(va) ? MeshA.WorldNormals[va].GetSafeNormal() : FVector::ZeroVector;
				const FVector NB = MeshB.WorldNormals.IsValidIndex(BestVB) ? MeshB.WorldNormals[BestVB].GetSafeNormal() : FVector::ZeroVector;
				if (!NA.IsNearlyZero() && !NB.IsNearlyZero())
				{
					const float AngDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(NA, NB), -1.0, 1.0))));
					NormDegs.Add(AngDeg);
					Out.NormMaxDeg = FMath::Max(Out.NormMaxDeg, AngDeg);
				}

				if (bHaveTangents)
				{
					const bool bMirroredHandednessFlip = bHaveBinormalSigns &&
						((MeshA.WorldBinormalSigns[va] * MeshB.WorldBinormalSigns[BestVB]) < 0.0f);
					if (bMirroredHandednessFlip)
					{
						TanDegs.Add(180.0f);
					}
					else
					{
						const FVector TA = MeshA.WorldTangents[va].GetSafeNormal();
						const FVector TB = MeshB.WorldTangents[BestVB].GetSafeNormal();
						if (!TA.IsNearlyZero() && !TB.IsNearlyZero())
						{
							const float TanDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(TA, TB), -1.0, 1.0))));
							TanDegs.Add(TanDeg);
						}
					}
				}
			}

			Out.PairedCount = GapsMm.Num();
			if (GapsMm.Num() > 0)
			{
				GapsMm.Sort();
				Out.GapP50Mm = QuantileSorted(GapsMm, 0.50f);
				Out.GapP95Mm = QuantileSorted(GapsMm, 0.95f);
				Out.GapMaxMm = GapsMm.Last();
			}
			if (NormDegs.Num() > 0)
			{
				NormDegs.Sort();
				Out.NormP50Deg = QuantileSorted(NormDegs, 0.50f);
				Out.NormP95Deg = QuantileSorted(NormDegs, 0.95f);
				Out.NormMaxDeg = NormDegs.Last();
			}
			if (TanDegs.Num() > 0)
			{
				TanDegs.Sort();
				Out.TanP95Deg = QuantileSorted(TanDegs, 0.95f);
			}
			return Out;
		}

		static void InspectMaterialSssAndVt(
			UPrimitiveComponent* Comp,
			FString& OutSssName,
			bool& OutUsesVt)
		{
			OutSssName = TEXT("None");
			OutUsesVt = false;
			if (!Comp) return;

			// Prefer actual skin/head/body material slots over non-skin slots (teeth, eyes, eyelashes, hide, lacrimal).
			// Combine slot name, material name, AND MID parent name so runtime RigLogic MaterialInstanceDynamic_N slots resolve accurately!
			const int32 NumMats = Comp->GetNumMaterials();
			const TArray<FName> SlotNames = Comp->GetMaterialSlotNames();
			UMaterialInterface* BestSkinMat = nullptr;
			int32 BestScore = -100;
			for (int32 m = 0; m < NumMats; ++m)
			{
				UMaterialInterface* Mat = Comp->GetMaterial(m);
				if (!Mat) continue;
				const FString SlotStr = SlotNames.IsValidIndex(m) ? SlotNames[m].ToString() : FString();
				const UMaterialInstanceDynamic* AsMid = Cast<UMaterialInstanceDynamic>(Mat);
				const FString ParentStr = (AsMid && AsMid->Parent) ? AsMid->Parent->GetName() : FString();
				const FString N = (SlotStr + TEXT("_") + Mat->GetName() + TEXT("_") + ParentStr).ToLower();
				int32 Score = 0;
				if (!IsSkinMaterialSlotName(SlotStr) || !IsSkinMaterialSlotName(Mat->GetName()) ||
					(!ParentStr.IsEmpty() && !IsSkinMaterialSlotName(ParentStr)))
				{
					Score -= 50;
				}
				if (N.Contains(TEXT("skin")) || N.Contains(TEXT("body")) || N.Contains(TEXT("head")) || N.Contains(TEXT("face")))
				{
					Score += 20;
				}
				if (N.Contains(TEXT("lod0")) || N.Contains(TEXT("lod1")))
				{
					Score += 5;
				}
				if (Mat->GetSubsurfaceProfile_Internal() != nullptr)
				{
					Score += 10;
				}
				if (Score > BestScore)
				{
					BestScore = Score;
					BestSkinMat = Mat;
				}
			}

			if (BestSkinMat)
			{
				if (USubsurfaceProfile* Sss = BestSkinMat->GetSubsurfaceProfile_Internal())
				{
					OutSssName = Sss->GetName();
				}
				TArray<UTexture*> UsedTextures;
				BestSkinMat->GetUsedTextures(UsedTextures);
				for (UTexture* Tex : UsedTextures)
				{
					if (Tex && Tex->VirtualTextureStreaming)
					{
						OutUsesVt = true;
						break;
					}
				}
			}
		}

		static float RgbDiffNorm(const FLinearColor& A, const FLinearColor& B)
		{
			const float DR = A.R - B.R;
			const float DG = A.G - B.G;
			const float DB = A.B - B.B;
			return FMath::Sqrt(FMath::Max(0.0f, (DR * DR + DG * DG + DB * DB) / 3.0f));
		}

		static bool ComposeSeamDifferentialStripPng(
			const FString& OutputPngPath,
			const FAovFrame& CompositeAov,
			const TArray<FLinearColor>& HdrBaseline,
			const TArray<uint8>& SeamAttrCode,
			const FString& FooterText)
		{
			const int32 W = CompositeAov.Width;
			const int32 H = CompositeAov.Height;
			if (W <= 0 || H <= 0 || CompositeAov.DepthPixels.Num() != W * H) return false;

			const int32 Pad = 8;
			const int32 HeaderH = 26;
			const int32 FooterH = 34;
			const int32 CanvasW = W * 4 + Pad * 5;
			const int32 CanvasH = HeaderH + H + FooterH + Pad * 2;
			TArray<FColor> Canvas;
			Canvas.Init(FColor(14, 16, 20, 255), CanvasW * CanvasH);

			static const TCHAR* Titles[4] = {
				TEXT("1. ZOOMED LIT (SSS+CS ON)"),
				TEXT("2. BASECOLOR AOV (VT/ALBEDO)"),
				TEXT("3. WORLD NORMAL AOV"),
				TEXT("4. SEAM STAGE ATTRIBUTION")
			};

			const FRotationMatrix CamBasis(CompositeAov.CamRot);
			const FVector CamFwd = CamBasis.GetScaledAxis(EAxis::X);
			const FVector CamRight = CamBasis.GetScaledAxis(EAxis::Y);
			const FVector CamUp = CamBasis.GetScaledAxis(EAxis::Z);

			const int32 TitleScale = (W >= 350) ? 2 : 1;
			const int32 TitleY = (TitleScale == 2) ? 6 : 10;
			for (int32 p = 0; p < 4; ++p)
			{
				const int32 Ox = Pad + p * (W + Pad);
				DrawBitmapText(Canvas, CanvasW, CanvasH, Titles[p], Ox + 4, TitleY, FColor(232, 236, 242, 255), TitleScale);

				for (int32 y = 0; y < H; ++y)
				{
					for (int32 x = 0; x < W; ++x)
					{
						const int32 Idx = y * W + x;
						const float D = CompositeAov.DepthPixels[Idx].R;
						const bool bFg = FMath::IsFinite(D) && D > 0.5f && D < 50000.0f;
						const FVector N = CompositeAov.NormalPixels.IsValidIndex(Idx)
							? FVector(CompositeAov.NormalPixels[Idx].R, CompositeAov.NormalPixels[Idx].G, CompositeAov.NormalPixels[Idx].B).GetSafeNormal()
							: FVector::ZeroVector;

						FColor OutC(22, 24, 30, 255);
						if (p == 0)
						{
							if (HdrBaseline.IsValidIndex(Idx) && bFg)
							{
								OutC = TonemapAcesToSrgb(HdrBaseline[Idx]);
							}
							else if (bFg)
							{
								OutC = ShadeClayNormal(N, CamFwd, CamRight, CamUp);
							}
						}
						else if (p == 1)
						{
							if (bFg && CompositeAov.BaseColorPixels.IsValidIndex(Idx))
							{
								const FLinearColor& BC = CompositeAov.BaseColorPixels[Idx];
								OutC = FColor(LinearToSrgbByte(BC.R), LinearToSrgbByte(BC.G), LinearToSrgbByte(BC.B), 255);
							}
						}
						else if (p == 2)
						{
							if (bFg && !N.IsNearlyZero())
							{
								OutC = FColor(
									static_cast<uint8>(FMath::Clamp((N.X * 0.5 + 0.5) * 255.0, 0.0, 255.0)),
									static_cast<uint8>(FMath::Clamp((N.Y * 0.5 + 0.5) * 255.0, 0.0, 255.0)),
									static_cast<uint8>(FMath::Clamp((N.Z * 0.5 + 0.5) * 255.0, 0.0, 255.0)),
									255);
							}
						}
						else
						{
							// Panel 4: Dark clay backdrop with vivid per-stage seam attribution colors
							// 1=Clean(Green), 2=GeoCrack(Red), 3=Normal(Orange), 4=BaseColor(Yellow),
							// 5=ContactShadow(Cyan), 6=SSS(Magenta), 7=Specular(Blue)
							if (bFg)
							{
								const FColor Clay = ShadeClayNormal(N, CamFwd, CamRight, CamUp);
								OutC = FColor(Clay.R / 2, Clay.G / 2, Clay.B / 2, 255);
							}
							const uint8 Code = SeamAttrCode.IsValidIndex(Idx) ? SeamAttrCode[Idx] : 0;
							if (Code == 1) OutC = FColor(45, 220, 110, 255);      // Clean seam (Green)
							else if (Code == 2) OutC = FColor(255, 40, 40, 255);  // Geo crack / depth step (Red)
							else if (Code == 3) OutC = FColor(255, 145, 30, 255); // Normal step (Orange)
							else if (Code == 4) OutC = FColor(255, 235, 50, 255); // BaseColor/VT (Yellow)
							else if (Code == 5) OutC = FColor(40, 235, 255, 255); // ContactShadow (Cyan)
							else if (Code == 6) OutC = FColor(255, 65, 225, 255); // SSS differential (Magenta)
							else if (Code == 7) OutC = FColor(85, 145, 255, 255); // Specular/Roughness (Blue)
						}

						Canvas[(HeaderH + y) * CanvasW + (Ox + x)] = OutC;
					}
				}
			}

			// Legend line on Panel 4 top-left corner + non-clipping crisp footer
			const int32 P4X = Pad + 3 * (W + Pad);
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("R:GEO O:NRM Y:BC C:CS M:SSS B:SPC G:OK"), P4X + 4, HeaderH + 6, FColor(245, 245, 245, 255), 1);
			const int32 FooterScale = (FooterText.Len() * 12 + Pad * 2 <= CanvasW) ? 2 : 1;
			DrawBitmapText(Canvas, CanvasW, CanvasH, FooterText, Pad, HeaderH + H + (FooterScale == 2 ? 10 : 12), FColor(235, 238, 244, 255), FooterScale);
			return SaveColorBufferToPng(OutputPngPath, CanvasW, CanvasH, Canvas);
		}

		static bool DoesSkeletalComponentCopyPoseFrom(const USkeletalMeshComponent* Follower, const USkeletalMeshComponent* CandidateDriver)
		{
			if (!Follower || !CandidateDriver || Follower == CandidateDriver) return false;
			auto InstanceCopiesFromDriver = [CandidateDriver](const UAnimInstance* AnimInst) -> bool
			{
				if (!IsValid(AnimInst) || !AnimInst->GetClass()) return false;
				const IAnimClassInterface* AnimIface = IAnimClassInterface::GetFromClass(AnimInst->GetClass());
				if (!AnimIface) return false;
				for (FStructProperty* NodeProp : AnimIface->GetAnimNodeProperties())
				{
					if (!NodeProp || !NodeProp->Struct || !NodeProp->Struct->GetName().Contains(TEXT("CopyPoseFromMesh"))) continue;
					if (const void* NodePtr = NodeProp->ContainerPtrToValuePtr<void>(AnimInst))
					{
						if (const FWeakObjectProperty* SourceWeakProp = CastField<FWeakObjectProperty>(NodeProp->Struct->FindPropertyByName(TEXT("SourceMeshComponent"))))
						{
							if (SourceWeakProp->GetPropertyValue_InContainer(NodePtr).Get() == CandidateDriver)
							{
								return true;
							}
						}
						else if (const FObjectPropertyBase* SourceObjProp = CastField<FObjectPropertyBase>(NodeProp->Struct->FindPropertyByName(TEXT("SourceMeshComponent"))))
						{
							if (SourceObjProp->GetObjectPropertyValue_InContainer(NodePtr) == CandidateDriver)
							{
								return true;
							}
						}
					}
				}
				return false;
			};
			if (InstanceCopiesFromDriver(Follower->GetAnimInstance())) return true;
			for (const UAnimInstance* LinkedInst : Follower->GetLinkedAnimInstances())
			{
				if (InstanceCopiesFromDriver(LinkedInst)) return true;
			}
			if (InstanceCopiesFromDriver(Follower->GetPostProcessInstance())) return true;
			return false;
		}
	}

	FModularSeamDifferentialReport RunModularSeamDifferentialOptics(
		UPrimitiveComponent* ComponentA,
		UPrimitiveComponent* ComponentB,
		int32 Resolution,
		const FString& OptionalDiagnosticStripPngPath,
		bool bAuditLods0To3,
		float SeamPairMaxSearchMm,
		float MaxAllowedGapP95Mm,
		float MaxAllowedNormalStepP95Deg,
		float MaxAllowedBaseColorStepP95,
		float MaxAllowedShadingStageStepP95)
	{
		using namespace SeamDiffInternal;

		FModularSeamDifferentialReport Report;
		if (!ComponentA || !ComponentB)
		{
			Report.PrimarySeamCause = TEXT("INVALID_INPUT");
			Report.FailureCodes.Add(TEXT("INVALID_INPUT"));
			Report.SummaryLog = TEXT("[AgentDataOptics — SeamDiff] Failed: ComponentA or ComponentB is null.");
			return Report;
		}

		FGCObjectScopeGuard GuardA(ComponentA);
		FGCObjectScopeGuard GuardB(ComponentB);
		Report.ComponentAName = ComponentA->GetName();
		Report.ComponentBName = ComponentB->GetName();

		const int32 SafeRes = FMath::Clamp(Resolution, 128, 1024);
		Report.bComponentACastsContactShadow = ComponentA->bCastContactShadow;
		Report.bComponentBCastsContactShadow = ComponentB->bCastContactShadow;
		InspectMaterialSssAndVt(ComponentA, Report.SubsurfaceProfileNameA, Report.bComponentAUsesVirtualTextures);
		InspectMaterialSssAndVt(ComponentB, Report.SubsurfaceProfileNameB, Report.bComponentBUsesVirtualTextures);
		Report.bSubsurfaceProfilesMatch = (Report.SubsurfaceProfileNameA == Report.SubsurfaceProfileNameB)
			|| (Report.SubsurfaceProfileNameA == TEXT("None") && Report.SubsurfaceProfileNameB == TEXT("None"));

		UWorld* World = ComponentA->GetWorld() ? ComponentA->GetWorld() : ComponentB->GetWorld();
		FCaptureSession Session(World, SafeRes);
		Report.bUsedHardwareRhi = Session.HasHardwareRhi();

		USkeletalMeshComponent* SkelA = Cast<USkeletalMeshComponent>(ComponentA);
		USkeletalMeshComponent* SkelB = Cast<USkeletalMeshComponent>(ComponentB);
		USkinnedMeshComponent* SkinnedA = Cast<USkinnedMeshComponent>(ComponentA);
		USkinnedMeshComponent* SkinnedB = Cast<USkinnedMeshComponent>(ComponentB);

		// Respect caller-requested SetForcedLOD() even when either actor owns a ULODSyncComponent (e.g. MetaHuman BP).
		// Note: ULODSyncComponent::UpdateLOD() itself sets ForcedLodModel = LOD + 1 on synced components even when ForcedLOD == -1.
		ULODSyncComponent* TopLodSync = ComponentA->GetOwner() ? ComponentA->GetOwner()->FindComponentByClass<ULODSyncComponent>() : nullptr;
		if (!TopLodSync && ComponentB->GetOwner())
		{
			TopLodSync = ComponentB->GetOwner()->FindComponentByClass<ULODSyncComponent>();
		}
		TWeakObjectPtr<ULODSyncComponent> WeakTopLodSync(TopLodSync);
		TWeakObjectPtr<USkinnedMeshComponent> WeakSkinnedA(SkinnedA);
		TWeakObjectPtr<USkinnedMeshComponent> WeakSkinnedB(SkinnedB);
		bool bTopLodSyncOwnsTarget = false;
		if (TopLodSync)
		{
			for (const FComponentSync& CS : TopLodSync->ComponentsToSync)
			{
				if (CS.Name == ComponentA->GetFName() || CS.Name == ComponentB->GetFName())
				{
					bTopLodSyncOwnsTarget = true;
					break;
				}
			}
		}
		const int32 SavedTopLodSyncForced = TopLodSync ? TopLodSync->ForcedLOD : -1;
		const int32 RawForcedA = SeamDiffInternal::GetRawForcedLodModel(SkinnedA);
		const int32 RawForcedB = SeamDiffInternal::GetRawForcedLodModel(SkinnedB);
		bool bModifiedTopLodSync = false;
		TWeakObjectPtr<USkeletalMeshComponent> WeakSkelA(SkelA);
		TWeakObjectPtr<USkeletalMeshComponent> WeakSkelB(SkelB);
		const bool bSavedSuppressNotifiesA = SkelA ? static_cast<bool>(SkelA->bSuppressNotifyEventDispatch) : false;
		const bool bSavedSuppressNotifiesB = SkelB ? static_cast<bool>(SkelB->bSuppressNotifyEventDispatch) : false;
		if (SkelA) SkelA->bSuppressNotifyEventDispatch = true;
		if (SkelB) SkelB->bSuppressNotifyEventDispatch = true;
		ON_SCOPE_EXIT
		{
			if (USkeletalMeshComponent* LiveSkelA = WeakSkelA.Get(); IsValid(LiveSkelA))
			{
				LiveSkelA->bSuppressNotifyEventDispatch = bSavedSuppressNotifiesA;
			}
			if (USkeletalMeshComponent* LiveSkelB = WeakSkelB.Get(); IsValid(LiveSkelB))
			{
				LiveSkelB->bSuppressNotifyEventDispatch = bSavedSuppressNotifiesB;
			}
			ULODSyncComponent* LiveLodSync = WeakTopLodSync.Get();
			USkinnedMeshComponent* LiveA = WeakSkinnedA.Get();
			USkinnedMeshComponent* LiveB = WeakSkinnedB.Get();
			if (IsValid(LiveLodSync) && bModifiedTopLodSync)
			{
				LiveLodSync->ForcedLOD = SavedTopLodSyncForced;
				LiveLodSync->UpdateLOD();
				if (SavedTopLodSyncForced < 0)
				{
					if (IsValid(LiveA) && RawForcedA > 0)
					{
						LiveA->SetForcedLOD(RawForcedA);
						LiveA->UpdateLODStatus();
						if (LiveA->IsRegistered()) LiveA->RecreateRenderState_Concurrent();
					}
					if (IsValid(LiveB) && RawForcedB > 0)
					{
						LiveB->SetForcedLOD(RawForcedB);
						LiveB->UpdateLODStatus();
						if (LiveB->IsRegistered()) LiveB->RecreateRenderState_Concurrent();
					}
				}
			}
		};
		const bool bDirectCallerForcedA = (SkinnedA != nullptr && RawForcedA > 0 && (!bTopLodSyncOwnsTarget || (RawForcedA - 1) != SkinnedA->GetPredictedLODLevel()));
		const bool bDirectCallerForcedB = (SkinnedB != nullptr && RawForcedB > 0 && (!bTopLodSyncOwnsTarget || (RawForcedB - 1) != SkinnedB->GetPredictedLODLevel()));
		const bool bCallerForcedLod =
			(TopLodSync != nullptr && bTopLodSyncOwnsTarget && TopLodSync->ForcedLOD >= 0) ||
			bDirectCallerForcedA || bDirectCallerForcedB;
		if (bCallerForcedLod)
		{
			if (TopLodSync && bTopLodSyncOwnsTarget && TopLodSync->ForcedLOD >= 0)
			{
				TopLodSync->UpdateLOD();
			}
			if (SkinnedA)
			{
				SkinnedA->UpdateLODStatus();
				SkinnedA->RecreateRenderState_Concurrent();
			}
			if (SkinnedB)
			{
				SkinnedB->UpdateLODStatus();
				SkinnedB->RecreateRenderState_Concurrent();
			}
		}

		const bool bIsGameWorld = (World != nullptr && World->IsGameWorld());
		// Determine leader/parent/CopyPoseFromMesh dependency order so attached, LeaderPose, and detached
		// CopyPoseFromMesh followers evaluate AFTER their driver regardless of (Body, Face) vs (Face, Body) arg order.
		const bool bADrivesB = (SkelA && SkelB) &&
			(SkelB->IsAttachedTo(SkelA) || (SkelB->LeaderPoseComponent.Get() == SkelA));
		const bool bBDrivesA = (SkelA && SkelB) && !bADrivesB &&
			(SkelA->IsAttachedTo(SkelB) ||
			 (SkelA->LeaderPoseComponent.Get() == SkelB) ||
			 SeamDiffInternal::DoesSkeletalComponentCopyPoseFrom(SkelA, SkelB));
		USkeletalMeshComponent* FirstSkel = bBDrivesA ? SkelB : SkelA;
		USkeletalMeshComponent* SecondSkel = bBDrivesA ? SkelA : SkelB;
		TWeakObjectPtr<UPrimitiveComponent> WeakCompA(ComponentA);
		TWeakObjectPtr<UPrimitiveComponent> WeakCompB(ComponentB);

		// In non-game Editor worlds (single-frame Python/MCP animation evaluation), refresh upstream IKRetarget driver
		// -> intermediates -> driver -> follower so attached CopyPoseFromMesh followers (e.g. ABP_Face) evaluate fresh poses; keep PIE untouched!
		if (!bIsGameWorld && FirstSkel && SecondSkel)
		{
			TArray<USkeletalMeshComponent*> UpstreamInterms;
			USkeletalMeshComponent* UpstreamDriver = ResolveExternalAnimationDriverComponent(FirstSkel, nullptr, &UpstreamInterms);
			FSkeletalAuditGuardOptions SeamTickOpts;
			SeamTickOpts.bEnableEditorAnimation = true;
			SeamTickOpts.bSuppressNotifies = true;
			SeamTickOpts.bDisableURO = true;
			SeamTickOpts.bUnpauseAnims = true;
			SeamTickOpts.bForceAlwaysTickPose = true;
			SeamTickOpts.bForceEnableAnimation = false; // Read-only audit respects bEnableAnimation=false
			FScopedSkeletalAuditGuard GuardUpstream((IsValid(UpstreamDriver) && UpstreamDriver != FirstSkel && UpstreamDriver != SecondSkel) ? UpstreamDriver : nullptr, SeamTickOpts);
			TArray<FScopedSkeletalAuditGuard> GuardUpstreamInterms;
			for (USkeletalMeshComponent* IC : UpstreamInterms)
			{
				if (IsValid(IC) && IC != FirstSkel && IC != SecondSkel && IC != UpstreamDriver)
				{
					GuardUpstreamInterms.Emplace(IC, SeamTickOpts);
				}
			}
			FScopedSkeletalAuditGuard GuardFirst(FirstSkel, SeamTickOpts);
			FScopedSkeletalAuditGuard GuardSecond((SecondSkel != FirstSkel) ? SecondSkel : nullptr, SeamTickOpts);

			auto RefreshEditorSkelIfValid = [](USkeletalMeshComponent* C)
			{
				if (!IsValid(C) || !C->IsRegistered()) return;
				TWeakObjectPtr<USkeletalMeshComponent> WC(C);
				C->TickAnimation(0.0f, false);
				if (USkeletalMeshComponent* C2 = WC.Get(); IsValid(C2))
				{
					C2->RefreshBoneTransforms();
					if (USkeletalMeshComponent* C3 = WC.Get(); IsValid(C3))
					{
						FinalizeBoneTransformsAndRefreshFollowers(C3, /*bMarkRenderDirty=*/true);
					}
				}
			};
			if (IsValid(UpstreamDriver) && UpstreamDriver != FirstSkel && UpstreamDriver != SecondSkel)
			{
				RefreshEditorSkelIfValid(UpstreamDriver);
			}
			for (USkeletalMeshComponent* IC : UpstreamInterms)
			{
				if (IsValid(IC) && IC != FirstSkel && IC != SecondSkel && IC != UpstreamDriver)
				{
					RefreshEditorSkelIfValid(IC);
				}
			}
			if (WeakCompA.IsValid() && WeakCompB.IsValid() && IsValid(FirstSkel))
			{
				RefreshEditorSkelIfValid(FirstSkel);
			}
			if (WeakCompA.IsValid() && WeakCompB.IsValid() && IsValid(SecondSkel))
			{
				RefreshEditorSkelIfValid(SecondSkel);
			}
		}
		if (!WeakCompA.IsValid() || !WeakCompB.IsValid())
		{
			Report.PrimarySeamCause = TEXT("GEOMETRY_READBACK_FAILED");
			Report.FailureCodes.Add(TEXT("GEOMETRY_READBACK_FAILED"));
			Report.SummaryLog = TEXT("[AgentDataOptics — SeamDiff] Failed: ComponentA or ComponentB became invalid during pose refresh.");
			return Report;
		}

		// Shared bone world-transform check when both are skeletal meshes (skip bones absent from active LOD RequiredBones
		// and guard against invalid transforms / NaN so LOD-culled bones never fabricate false SEAM_POSE_OR_BONE_DESYNC).
		if (SkelA && SkelB && WeakCompA.IsValid() && WeakCompB.IsValid())
		{
			auto IsBoneActiveAtCurrentLod = [](const USkeletalMeshComponent* Skel, FName BoneName, int32 LocalBoneIdx) -> bool
			{
				if (!Skel) return false;
				if (const USkeletalMeshComponent* LeaderSkel = Cast<USkeletalMeshComponent>(Skel->LeaderPoseComponent.Get()))
				{
					const int32 LeaderIdx = LeaderSkel->GetBoneIndex(BoneName);
					if (LeaderIdx == INDEX_NONE) return false;
					return LeaderSkel->RequiredBones.IsEmpty() || LeaderSkel->RequiredBones.Contains(static_cast<FBoneIndexType>(LeaderIdx));
				}
				return Skel->RequiredBones.IsEmpty() || Skel->RequiredBones.Contains(static_cast<FBoneIndexType>(LocalBoneIdx));
			};

			static const TCHAR* SeamBones[] = {
				TEXT("spine_04"), TEXT("spine_05"),
				TEXT("clavicle_l"), TEXT("clavicle_r"),
				TEXT("neck_01"), TEXT("neck_02"), TEXT("head")
			};
			float WorstNormalizedBoneError = -1.0f;
			for (const TCHAR* BoneStr : SeamBones)
			{
				const FName BoneName(BoneStr);
				const int32 IdxA = SkelA->GetBoneIndex(BoneName);
				const int32 IdxB = SkelB->GetBoneIndex(BoneName);
				if (IdxA != INDEX_NONE && IdxB != INDEX_NONE)
				{
					if (!IsBoneActiveAtCurrentLod(SkelA, BoneName, IdxA) ||
						!IsBoneActiveAtCurrentLod(SkelB, BoneName, IdxB))
					{
						continue;
					}
					FTransform TA = FTransform::Identity;
					FTransform TB = FTransform::Identity;
					if (!TryGetValidBoneWorldTransform(SkelA, IdxA, TA, /*bAllowRefPoseFallback=*/false) ||
						!TryGetValidBoneWorldTransform(SkelB, IdxB, TB, /*bAllowRefPoseFallback=*/false))
					{
						continue;
					}
					const bool bValidTransforms = !TA.ContainsNaN() && !TB.ContainsNaN();
					const double RawDeltaMm = bValidTransforms ? (FVector::Distance(TA.GetLocation(), TB.GetLocation()) * 10.0) : 9999.0;
					const double RawRotDeg = bValidTransforms ? FMath::RadiansToDegrees(TA.GetRotation().AngularDistance(TB.GetRotation())) : 180.0;
					const float DeltaMm = FMath::IsFinite(RawDeltaMm) ? static_cast<float>(RawDeltaMm) : 9999.0f;
					const float RotDeg = FMath::IsFinite(RawRotDeg) ? static_cast<float>(RawRotDeg) : 180.0f;
					Report.MaxSharedBoneDeltaMm = FMath::Max(Report.MaxSharedBoneDeltaMm, DeltaMm);
					Report.MaxSharedBoneRotDeltaDeg = FMath::Max(Report.MaxSharedBoneRotDeltaDeg, RotDeg);
					const float NormErr = (DeltaMm / 0.5f) + (RotDeg / 0.5f);
					if (NormErr > WorstNormalizedBoneError)
					{
						WorstNormalizedBoneError = NormErr;
						Report.WorstSharedBoneName = BoneStr;
					}
				}
			}
		}

		TArray<UPrimitiveComponent*> BothComps = { ComponentA, ComponentB };
		if (bBDrivesA)
		{
			BothComps = { ComponentB, ComponentA };
		}
		else if (!bADrivesB)
		{
			SortComponentsBodyFaceFirst(BothComps);
		}
		Session.PrepareFrameForComponents(BothComps);
		if (bCallerForcedLod && Session.HasHardwareRhi())
		{
			// Warm GPU SkinCache at the newly forced LOD so Stage 1 VRAM readback and Stage 2 AOVs match the requested LOD
			const FBox CombinedWarm = ComponentA->Bounds.GetBox() + ComponentB->Bounds.GetBox();
			const FVector WarmFocus = CombinedWarm.IsValid ? CombinedWarm.GetCenter() : ComponentA->GetComponentLocation();
			const FVector WarmCamLoc = WarmFocus + FVector(0.0, 90.0, 0.0);
			const FRotator WarmCamRot = (WarmFocus - WarmCamLoc).Rotation();
			FAovFrame WarmAov;
			Session.CaptureAovFrame(BothComps, WarmCamLoc, WarmCamRot, true, 80.0f, false, false, WarmAov);
			Session.InvalidateComponentCache();
		}

		// Dispatch Body/driver strictly BEFORE follower/Garment so any GPU UMeshDeformer reads current-frame VRAM.
		const bool bDispatchBFirst = (BothComps.Num() >= 2 && BothComps[0] == ComponentB);
		const FActualGpuMeshReadbackData* GeomA = nullptr;
		const FActualGpuMeshReadbackData* GeomB = nullptr;
		if (bDispatchBFirst)
		{
			GeomB = Session.GetOrReadGeometry(ComponentB);
			GeomA = Session.GetOrReadGeometry(ComponentA);
		}
		else
		{
			GeomA = Session.GetOrReadGeometry(ComponentA);
			GeomB = Session.GetOrReadGeometry(ComponentB);
		}
		if (!GeomA || !GeomB)
		{
			Report.PrimarySeamCause = TEXT("GEOMETRY_READBACK_FAILED");
			Report.FailureCodes.Add(TEXT("GEOMETRY_READBACK_FAILED"));
			Report.SummaryLog = TEXT("[AgentDataOptics — SeamDiff] Failed: Unable to read geometry for ComponentA or ComponentB.");
			return Report;
		}

		Report.ActiveLodA = GeomA->ActiveLOD;
		Report.ActiveLodB = GeomB->ActiveLOD;

		// Stage 1: Active-LOD 3D open-boundary paired VRAM audit
		const FPairedSeamAudit ActiveAudit = AuditPairedSeamGeometry(*GeomA, *GeomB, SeamPairMaxSearchMm);
		Report.PairedSeamVertexCount = ActiveAudit.PairedCount;
		Report.VramPositionGapP50Mm = ActiveAudit.GapP50Mm;
		Report.VramPositionGapP95Mm = ActiveAudit.GapP95Mm;
		Report.VramPositionGapMaxMm = ActiveAudit.GapMaxMm;
		Report.VramNormalDivergenceP50Deg = ActiveAudit.NormP50Deg;
		Report.VramNormalDivergenceP95Deg = ActiveAudit.NormP95Deg;
		Report.VramNormalDivergenceMaxDeg = ActiveAudit.NormMaxDeg;
		Report.VramTangentDivergenceP95Deg = ActiveAudit.TanP95Deg;
		Report.WorstGapWorldLocation = ActiveAudit.WorstGapWorld;

		if (ActiveAudit.SeamBounds.IsValid)
		{
			Report.SeamCentroidWorld = ActiveAudit.SeamBounds.GetCenter();
			Report.SeamSpanCm = static_cast<float>(ActiveAudit.SeamBounds.GetSize().GetMax());
		}
		else
		{
			const FBox Combined = ComponentA->Bounds.GetBox() + ComponentB->Bounds.GetBox();
			Report.SeamCentroidWorld = Combined.GetCenter();
			Report.SeamSpanCm = static_cast<float>(FMath::Clamp(Combined.GetSize().GetMax() * 0.35, 12.0, 45.0));
		}

		// Stage 2: Zoomed 4-view Differential AOV Attribution — runs BEFORE the optional LOD0..3 sweep so live PIE
		// async lag and active-LOD rendering state are captured 100% untouched before any LOD switching occurs.
		FVector FrontDir = ComponentA->GetComponentQuat().RotateVector(FVector::RightVector).GetSafeNormal();
		FVector SideDir = ComponentA->GetComponentQuat().RotateVector(FVector::ForwardVector).GetSafeNormal();
		FVector UpDir = FVector::UpVector;
		if (SkelA)
		{
			const FIntrinsicCharacterFrame CharFrame = DeriveIntrinsicCharacterFrame(SkelA, /*bAllowRefPoseFallback=*/true);
			FrontDir = CharFrame.FwdAxis;
			SideDir = CharFrame.LeftAxis;
			UpDir = CharFrame.UpAxis;
		}
		if (FrontDir.IsNearlyZero()) FrontDir = FVector::RightVector;
		if (SideDir.IsNearlyZero()) SideDir = FVector::ForwardVector;
		if (UpDir.IsNearlyZero()) UpDir = FVector::UpVector;

		const float SeamOrthoWidth = FMath::Clamp(Report.SeamSpanCm * 1.45f, 16.0f, 48.0f);
		const float SeamCamDist = FMath::Max(SeamOrthoWidth * 3.0f, 75.0f);

		struct FSeamViewSpec
		{
			const TCHAR* Name;
			FVector OutDir;
			FVector UpHint;
		};
		const FSeamViewSpec SeamViews[4] = {
			{ TEXT("FrontCollar"),   FrontDir, UpDir },
			{ TEXT("SideNeck"),      (SideDir * 0.8660 + FrontDir * 0.5000).GetSafeNormal(), UpDir },
			{ TEXT("OverheadTrap"),  (FrontDir * 0.3420 + UpDir * 0.9397).GetSafeNormal(), -FrontDir },
			{ TEXT("BackNeck"),      -FrontDir, UpDir },
		};

		TArray<float> AllDepthStepsMm;
		TArray<float> AllNormalStepsDeg;
		TArray<float> AllBaseColorSteps;
		TArray<float> AllLitSteps;
		TArray<float> AllCsContribs;
		TArray<float> AllSssContribs;
		TArray<float> AllSpecContribs;
		double SignedLumaBiasSum = 0.0;
		int32 SignedLumaBiasCount = 0;

		float BestViewStripScore = -1.0f;
		FAovFrame BestStripAov;
		TArray<FLinearColor> BestStripHdr;
		TArray<uint8> BestStripAttrCode;

		const TArray<UPrimitiveComponent*> OnlyA = { ComponentA };
		const TArray<UPrimitiveComponent*> OnlyB = { ComponentB };
		const TArray<const FActualGpuMeshReadbackData*> GeomBoth = { GeomA, GeomB };
		const TArray<const FActualGpuMeshReadbackData*> GeomOnlyA = { GeomA };
		const TArray<const FActualGpuMeshReadbackData*> GeomOnlyB = { GeomB };
		const bool bCompAPurelyTrans = IsComponentPurelyTranslucentMaterial(ComponentA);
		const bool bCompBPurelyTrans = IsComponentPurelyTranslucentMaterial(ComponentB);
		const bool bCompAHasTranslucent = bCompAPurelyTrans || DoesComponentUseAnyTranslucentMaterial(ComponentA);
		const bool bCompBHasTranslucent = bCompBPurelyTrans || DoesComponentUseAnyTranslucentMaterial(ComponentB);
		TArray<const FActualGpuMeshReadbackData*> PureTranslucentBothGeoms;
		TArray<const FActualGpuMeshReadbackData*> MixedTranslucentBothGeoms;
		if (bCompAHasTranslucent && GeomA && GeomA->Indices.Num() >= 3)
		{
			(bCompAPurelyTrans ? PureTranslucentBothGeoms : MixedTranslucentBothGeoms).Add(GeomA);
		}
		if (bCompBHasTranslucent && GeomB && GeomB->Indices.Num() >= 3)
		{
			(bCompBPurelyTrans ? PureTranslucentBothGeoms : MixedTranslucentBothGeoms).Add(GeomB);
		}

		const int32 TotalPx = SafeRes * SafeRes;
		const float MaxValidDepth = SeamCamDist + SeamOrthoWidth * 3.0f;
		auto IsFgDepth = [MaxValidDepth](float D) -> bool
		{
			return FMath::IsFinite(D) && D > 0.5f && D < MaxValidDepth;
		};
		auto IsFiniteColor = [](const FLinearColor& C) -> bool
		{
			return FMath::IsFinite(C.R) && FMath::IsFinite(C.G) && FMath::IsFinite(C.B);
		};

		for (int32 vIdx = 0; vIdx < 4; ++vIdx)
		{
			const FVector CamLoc = Report.SeamCentroidWorld + SeamViews[vIdx].OutDir * SeamCamDist;
			const FRotator CamRot = FRotationMatrix::MakeFromXZ(-SeamViews[vIdx].OutDir, SeamViews[vIdx].UpHint).Rotator();

			FAovFrame CompAllAov, AovA, AovB;
			TArray<FLinearColor> HdrBaseline, HdrNoCs, HdrNoSss, HdrNoSpec;

			if (Session.HasHardwareRhi())
			{
				if (vIdx == 0 || Report.bComponentAUsesVirtualTextures || Report.bComponentBUsesVirtualTextures)
				{
					Session.WarmupVirtualTextures(BothComps, CamLoc, CamRot, /*bOrtho=*/true, SeamOrthoWidth, (vIdx == 0) ? 5 : 4);
				}
				Session.CaptureAovFrame(BothComps, CamLoc, CamRot, /*bOrtho=*/true, SeamOrthoWidth, /*bBase=*/true, /*bHdr=*/false, CompAllAov);
				Session.CaptureAovFrame(OnlyA, CamLoc, CamRot, /*bOrtho=*/true, SeamOrthoWidth, /*bBase=*/false, /*bHdr=*/false, AovA);
				Session.CaptureAovFrame(OnlyB, CamLoc, CamRot, /*bOrtho=*/true, SeamOrthoWidth, /*bBase=*/false, /*bHdr=*/false, AovB);
				// For mixed opaque+translucent meshes (e.g. MetaHuman Face with tearlines/cornea), fill ONLY GPU background pixels
				// (CloserDepthBiasCm = -1.0f) so real GPU normal-mapped skin seams & ownership are NEVER clobbered!
				if (PureTranslucentBothGeoms.Num() > 0)
				{
					MergeSoftwareTranslucentIntoAovFrame(CompAllAov, PureTranslucentBothGeoms, CamLoc, CamRot, /*bOrthographic=*/true, SeamOrthoWidth, SafeRes, MaxValidDepth, /*bPreserveExistingHdr=*/true, nullptr, 0.0f);
				}
				if (MixedTranslucentBothGeoms.Num() > 0)
				{
					MergeSoftwareTranslucentIntoAovFrame(CompAllAov, MixedTranslucentBothGeoms, CamLoc, CamRot, /*bOrthographic=*/true, SeamOrthoWidth, SafeRes, MaxValidDepth, /*bPreserveExistingHdr=*/true, nullptr, -1.0f);
				}
				if (bCompAHasTranslucent && GeomA && GeomA->Indices.Num() >= 3)
				{
					MergeSoftwareTranslucentIntoAovFrame(AovA, GeomOnlyA, CamLoc, CamRot, /*bOrthographic=*/true, SeamOrthoWidth, SafeRes, MaxValidDepth, /*bPreserveExistingHdr=*/true, nullptr, bCompAPurelyTrans ? 0.0f : -1.0f);
				}
				if (bCompBHasTranslucent && GeomB && GeomB->Indices.Num() >= 3)
				{
					MergeSoftwareTranslucentIntoAovFrame(AovB, GeomOnlyB, CamLoc, CamRot, /*bOrthographic=*/true, SeamOrthoWidth, SafeRes, MaxValidDepth, /*bPreserveExistingHdr=*/true, nullptr, bCompBPurelyTrans ? 0.0f : -1.0f);
				}

				FCaptureShowFlagOverrides FlagsBase;
				FlagsBase.bSubsurfaceScattering = true;
				FlagsBase.bContactShadows = true;
				FlagsBase.bSpecular = true;
				Session.CaptureHdrPassWithShowFlags(BothComps, CamLoc, CamRot, true, SeamOrthoWidth, FlagsBase, HdrBaseline);

				FCaptureShowFlagOverrides FlagsNoCs = FlagsBase;
				FlagsNoCs.bContactShadows = false;
				Session.CaptureHdrPassWithShowFlags(BothComps, CamLoc, CamRot, true, SeamOrthoWidth, FlagsNoCs, HdrNoCs);

				FCaptureShowFlagOverrides FlagsNoSss = FlagsBase;
				FlagsNoSss.bSubsurfaceScattering = false;
				Session.CaptureHdrPassWithShowFlags(BothComps, CamLoc, CamRot, true, SeamOrthoWidth, FlagsNoSss, HdrNoSss);

				FCaptureShowFlagOverrides FlagsNoSpec = FlagsBase;
				FlagsNoSpec.bSpecular = false;
				Session.CaptureHdrPassWithShowFlags(BothComps, CamLoc, CamRot, true, SeamOrthoWidth, FlagsNoSpec, HdrNoSpec);
			}
			else
			{
				FCaptureSession::SoftwareRasterizeAovFrame(GeomBoth, CamLoc, CamRot, true, SeamOrthoWidth, SafeRes, CompAllAov);
				FCaptureSession::SoftwareRasterizeAovFrame(GeomOnlyA, CamLoc, CamRot, true, SeamOrthoWidth, SafeRes, AovA);
				FCaptureSession::SoftwareRasterizeAovFrame(GeomOnlyB, CamLoc, CamRot, true, SeamOrthoWidth, SafeRes, AovB);
			}

			if (CompAllAov.DepthPixels.Num() != TotalPx || CompAllAov.NormalPixels.Num() != TotalPx ||
				AovA.DepthPixels.Num() != TotalPx || AovB.DepthPixels.Num() != TotalPx)
			{
				continue;
			}
			++Report.EvaluatedViewCount;

			const bool bHasDiffHdr = (HdrBaseline.Num() == TotalPx && HdrNoCs.Num() == TotalPx && HdrNoSss.Num() == TotalPx && HdrNoSpec.Num() == TotalPx);
			const bool bHasBaseColor = (CompAllAov.BaseColorPixels.Num() == TotalPx);

			TArray<int8> Owner;
			Owner.Init(-1, TotalPx);
			for (int32 i = 0; i < TotalPx; ++i)
			{
				const float DA = AovA.DepthPixels[i].R;
				const float DB = AovB.DepthPixels[i].R;
				const bool bA = IsFgDepth(DA);
				const bool bB = IsFgDepth(DB);
				if (bA && bB) Owner[i] = (DA <= DB) ? 0 : 1;
				else if (bA) Owner[i] = 0;
				else if (bB) Owner[i] = 1;
			}

			// First pass: estimate interior baseline gradients with per-channel finite guards so a single NaN/Inf pixel
			// can never poison interior means or enter TArray::Sort().
			double IntDepthSum = 0.0, IntNormSum = 0.0, IntBcSum = 0.0, IntLitSum = 0.0, IntCsSum = 0.0, IntSssSum = 0.0, IntSpecSum = 0.0;
			int32 IntDepthCount = 0, IntNormCount = 0, IntBcCount = 0, IntLitCount = 0, IntCsCount = 0, IntSssCount = 0, IntSpecCount = 0;
			for (int32 y = 2; y < SafeRes - 2; y += 2)
			{
				for (int32 x = 2; x < SafeRes - 2; x += 2)
				{
					const int32 Idx = y * SafeRes + x;
					const int8 Own = Owner[Idx];
					if (Own < 0) continue;
					const int32 NIdx = Idx + 1;
					if (Owner[NIdx] != Own) continue;
					const float D0 = CompAllAov.DepthPixels[Idx].R;
					const float D1 = CompAllAov.DepthPixels[NIdx].R;
					if (!IsFgDepth(D0) || !IsFgDepth(D1) || FMath::Abs(D0 - D1) > 1.5f) continue;

					IntDepthSum += static_cast<double>(FMath::Abs(D0 - D1) * 10.0f);
					++IntDepthCount;

					if (IsFiniteColor(CompAllAov.NormalPixels[Idx]) && IsFiniteColor(CompAllAov.NormalPixels[NIdx]))
					{
						const FVector N0 = FVector(CompAllAov.NormalPixels[Idx].R, CompAllAov.NormalPixels[Idx].G, CompAllAov.NormalPixels[Idx].B).GetSafeNormal();
						const FVector N1 = FVector(CompAllAov.NormalPixels[NIdx].R, CompAllAov.NormalPixels[NIdx].G, CompAllAov.NormalPixels[NIdx].B).GetSafeNormal();
						if (!N0.IsNearlyZero() && !N1.IsNearlyZero())
						{
							const double Ang = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(N0, N1), -1.0, 1.0)));
							if (FMath::IsFinite(Ang))
							{
								IntNormSum += Ang;
								++IntNormCount;
							}
						}
					}
					if (bHasBaseColor && IsFiniteColor(CompAllAov.BaseColorPixels[Idx]) && IsFiniteColor(CompAllAov.BaseColorPixels[NIdx]))
					{
						const float BcStep = RgbDiffNorm(CompAllAov.BaseColorPixels[Idx], CompAllAov.BaseColorPixels[NIdx]);
						if (FMath::IsFinite(BcStep))
						{
							IntBcSum += BcStep;
							++IntBcCount;
						}
					}
					if (bHasDiffHdr && IsFiniteColor(HdrBaseline[Idx]) && IsFiniteColor(HdrBaseline[NIdx]))
					{
						const float LitStep = RgbDiffNorm(HdrBaseline[Idx], HdrBaseline[NIdx]);
						if (FMath::IsFinite(LitStep))
						{
							IntLitSum += LitStep;
							++IntLitCount;
						}
						if (IsFiniteColor(HdrNoCs[Idx]) && IsFiniteColor(HdrNoCs[NIdx]))
						{
							const float CsStep = RgbDiffNorm(HdrBaseline[Idx] - HdrNoCs[Idx], HdrBaseline[NIdx] - HdrNoCs[NIdx]);
							if (FMath::IsFinite(CsStep)) { IntCsSum += CsStep; ++IntCsCount; }
						}
						if (IsFiniteColor(HdrNoSss[Idx]) && IsFiniteColor(HdrNoSss[NIdx]))
						{
							const float SssStep = RgbDiffNorm(HdrBaseline[Idx] - HdrNoSss[Idx], HdrBaseline[NIdx] - HdrNoSss[NIdx]);
							if (FMath::IsFinite(SssStep)) { IntSssSum += SssStep; ++IntSssCount; }
						}
						if (IsFiniteColor(HdrNoSpec[Idx]) && IsFiniteColor(HdrNoSpec[NIdx]))
						{
							const float SpecStep = RgbDiffNorm(HdrBaseline[Idx] - HdrNoSpec[Idx], HdrBaseline[NIdx] - HdrNoSpec[NIdx]);
							if (FMath::IsFinite(SpecStep)) { IntSpecSum += SpecStep; ++IntSpecCount; }
						}
					}
				}
			}
			const float MeanIntDepthMm = (IntDepthCount > 0) ? static_cast<float>(IntDepthSum / IntDepthCount) : 0.0f;
			const float MeanIntNorm = (IntNormCount > 0) ? static_cast<float>(IntNormSum / IntNormCount) : 0.0f;
			const float MeanIntBc = (IntBcCount > 0) ? static_cast<float>(IntBcSum / IntBcCount) : 0.0f;
			const float MeanIntLit = (IntLitCount > 0) ? static_cast<float>(IntLitSum / IntLitCount) : 0.0f;
			const float MeanIntCs = (IntCsCount > 0) ? static_cast<float>(IntCsSum / IntCsCount) : 0.0f;
			const float MeanIntSss = (IntSssCount > 0) ? static_cast<float>(IntSssSum / IntSssCount) : 0.0f;
			const float MeanIntSpec = (IntSpecCount > 0) ? static_cast<float>(IntSpecSum / IntSpecCount) : 0.0f;

			TArray<uint8> ViewAttrCode;
			ViewAttrCode.Init(0, TotalPx);
			float ViewScoreSum = 0.0f;
			int32 ViewBoundaryCount = 0;
			int32 ViewCrackCount = 0;

			for (int32 y = 2; y < SafeRes - 2; ++y)
			{
				for (int32 x = 2; x < SafeRes - 2; ++x)
				{
					const int32 Idx = y * SafeRes + x;
					const int8 Own0 = Owner[Idx];

					// Check 1..6 px background crack sandwiched between ComponentA and ComponentB at matching seam depth
					if (Own0 < 0)
					{
						auto IsMatingCrackAlongAxis = [&](int32 StepX, int32 StepY) -> bool
						{
							constexpr int32 MaxCrackHalfSpan = 6;
							int32 NegIdx = INDEX_NONE;
							int32 NegDist = 0;
							for (int32 d = 1; d <= MaxCrackHalfSpan; ++d)
							{
								const int32 nx = x - StepX * d;
								const int32 ny = y - StepY * d;
								if (nx < 0 || nx >= SafeRes || ny < 0 || ny >= SafeRes) break;
								const int32 cand = ny * SafeRes + nx;
								if (Owner[cand] >= 0)
								{
									NegIdx = cand;
									NegDist = d;
									break;
								}
							}
							if (NegIdx == INDEX_NONE) return false;
							int32 PosIdx = INDEX_NONE;
							const int32 MaxPosDist = MaxCrackHalfSpan - NegDist + 1;
							for (int32 d = 1; d <= MaxPosDist; ++d)
							{
								const int32 px = x + StepX * d;
								const int32 py = y + StepY * d;
								if (px < 0 || px >= SafeRes || py < 0 || py >= SafeRes) break;
								const int32 cand = py * SafeRes + px;
								if (Owner[cand] >= 0)
								{
									PosIdx = cand;
									break;
								}
							}
							if (PosIdx == INDEX_NONE || Owner[NegIdx] == Owner[PosIdx]) return false;
							const float DL = (Owner[NegIdx] == 0) ? AovA.DepthPixels[NegIdx].R : AovB.DepthPixels[NegIdx].R;
							const float DR = (Owner[PosIdx] == 0) ? AovA.DepthPixels[PosIdx].R : AovB.DepthPixels[PosIdx].R;
							return IsFgDepth(DL) && IsFgDepth(DR) && FMath::Abs(DL - DR) < 2.5f;
						};
						if (IsMatingCrackAlongAxis(1, 0) || IsMatingCrackAlongAxis(0, 1))
						{
							++Report.BackgroundCrackPixelCount;
							++ViewCrackCount;
							ViewAttrCode[Idx] = 2; // Red = GeoCrack
							ViewScoreSum += 25.0f;
						}
						continue;
					}

					const int32 Offsets[2] = { 1, SafeRes };
					for (int32 dir = 0; dir < 2; ++dir)
					{
						const int32 NIdx = Idx + Offsets[dir];
						const int8 Own1 = Owner[NIdx];
						if (Own1 < 0 || Own1 == Own0) continue;

						const int32 IdxA = (Own0 == 0) ? Idx : NIdx;
						const int32 IdxB = (Own0 == 0) ? NIdx : Idx;
						const float DA = AovA.DepthPixels[IdxA].R;
						const float DB = AovB.DepthPixels[IdxB].R;
						if (!IsFgDepth(DA) || !IsFgDepth(DB)) continue;

						const float RawDepthStepMm = FMath::Abs(DA - DB) * 10.0f;
						if (RawDepthStepMm > 35.0f) continue; // Genuine occlusion silhouette, not a mating seam

						// Subtract local interior depth slope along the exact crossing direction so steep oblique/overhead views don't false-positive on smooth welded surfaces
						float LocalSlopeMm = MeanIntDepthMm;
						const int32 Step = Offsets[dir];
						const int32 Back0 = Idx - Step;
						const int32 Fwd1 = NIdx + Step;
						if (Owner.IsValidIndex(Back0) && Owner[Back0] == Own0)
						{
							const float D0 = (Own0 == 0) ? AovA.DepthPixels[Idx].R : AovB.DepthPixels[Idx].R;
							const float DPrev = (Own0 == 0) ? AovA.DepthPixels[Back0].R : AovB.DepthPixels[Back0].R;
							if (IsFgDepth(DPrev)) LocalSlopeMm = FMath::Max(LocalSlopeMm, FMath::Abs(D0 - DPrev) * 10.0f);
						}
						if (Owner.IsValidIndex(Fwd1) && Owner[Fwd1] == Own1)
						{
							const float D1 = (Own1 == 0) ? AovA.DepthPixels[NIdx].R : AovB.DepthPixels[NIdx].R;
							const float DNext = (Own1 == 0) ? AovA.DepthPixels[Fwd1].R : AovB.DepthPixels[Fwd1].R;
							if (IsFgDepth(DNext)) LocalSlopeMm = FMath::Max(LocalSlopeMm, FMath::Abs(DNext - D1) * 10.0f);
						}
						const float DepthStepMm = FMath::Max(0.0f, RawDepthStepMm - LocalSlopeMm);

						++Report.TotalBoundaryPixelCount;
						++ViewBoundaryCount;
						if (FMath::IsFinite(DepthStepMm))
						{
							AllDepthStepsMm.Add(DepthStepMm);
						}

						float ExcessNormDeg = 0.0f;
						if (IsFiniteColor(CompAllAov.NormalPixels[IdxA]) && IsFiniteColor(CompAllAov.NormalPixels[IdxB]))
						{
							const FVector NA = FVector(CompAllAov.NormalPixels[IdxA].R, CompAllAov.NormalPixels[IdxA].G, CompAllAov.NormalPixels[IdxA].B).GetSafeNormal();
							const FVector NB = FVector(CompAllAov.NormalPixels[IdxB].R, CompAllAov.NormalPixels[IdxB].G, CompAllAov.NormalPixels[IdxB].B).GetSafeNormal();
							if (!NA.IsNearlyZero() && !NB.IsNearlyZero())
							{
								const float RawNormDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(NA, NB), -1.0, 1.0))));
								const float CandidateNorm = FMath::Max(0.0f, RawNormDeg - MeanIntNorm);
								if (FMath::IsFinite(CandidateNorm))
								{
									ExcessNormDeg = CandidateNorm;
									AllNormalStepsDeg.Add(ExcessNormDeg);
								}
							}
						}

						float ExcessBc = 0.0f;
						if (bHasBaseColor && IsFiniteColor(CompAllAov.BaseColorPixels[IdxA]) && IsFiniteColor(CompAllAov.BaseColorPixels[IdxB]))
						{
							const float RawBc = RgbDiffNorm(CompAllAov.BaseColorPixels[IdxA], CompAllAov.BaseColorPixels[IdxB]);
							const float CandidateBc = FMath::Max(0.0f, RawBc - MeanIntBc);
							if (FMath::IsFinite(CandidateBc))
							{
								ExcessBc = CandidateBc;
								AllBaseColorSteps.Add(ExcessBc);
							}
							const double LumaDiff = static_cast<double>(LinearLuminance(CompAllAov.BaseColorPixels[IdxA]) - LinearLuminance(CompAllAov.BaseColorPixels[IdxB]));
							if (FMath::IsFinite(LumaDiff))
							{
								SignedLumaBiasSum += LumaDiff;
								++SignedLumaBiasCount;
							}
						}

						float ExcessLit = 0.0f, ExcessCs = 0.0f, ExcessSss = 0.0f, ExcessSpec = 0.0f;
						if (bHasDiffHdr && IsFiniteColor(HdrBaseline[IdxA]) && IsFiniteColor(HdrBaseline[IdxB]))
						{
							const float CandLit = FMath::Max(0.0f, RgbDiffNorm(HdrBaseline[IdxA], HdrBaseline[IdxB]) - MeanIntLit);
							if (FMath::IsFinite(CandLit))
							{
								ExcessLit = CandLit;
								AllLitSteps.Add(ExcessLit);
							}
							if (IsFiniteColor(HdrNoCs[IdxA]) && IsFiniteColor(HdrNoCs[IdxB]))
							{
								const float CandCs = FMath::Max(0.0f, RgbDiffNorm(HdrBaseline[IdxA] - HdrNoCs[IdxA], HdrBaseline[IdxB] - HdrNoCs[IdxB]) - MeanIntCs);
								if (FMath::IsFinite(CandCs))
								{
									ExcessCs = CandCs;
									AllCsContribs.Add(ExcessCs);
								}
							}
							if (IsFiniteColor(HdrNoSss[IdxA]) && IsFiniteColor(HdrNoSss[IdxB]))
							{
								const float CandSss = FMath::Max(0.0f, RgbDiffNorm(HdrBaseline[IdxA] - HdrNoSss[IdxA], HdrBaseline[IdxB] - HdrNoSss[IdxB]) - MeanIntSss);
								if (FMath::IsFinite(CandSss))
								{
									ExcessSss = CandSss;
									AllSssContribs.Add(ExcessSss);
								}
							}
							if (IsFiniteColor(HdrNoSpec[IdxA]) && IsFiniteColor(HdrNoSpec[IdxB]))
							{
								const float CandSpec = FMath::Max(0.0f, RgbDiffNorm(HdrBaseline[IdxA] - HdrNoSpec[IdxA], HdrBaseline[IdxB] - HdrNoSpec[IdxB]) - MeanIntSpec);
								if (FMath::IsFinite(CandSpec))
								{
									ExcessSpec = CandSpec;
									AllSpecContribs.Add(ExcessSpec);
								}
							}
						}

						// Attribute pixel on Panel 4 heatmap by its dominant exceeding stage
						uint8 Code = 1; // Green = Clean
						float DomRatio = 1.0f;
						auto CheckDom = [&](float Val, float Thresh, uint8 Candidate)
						{
							if (Thresh > 1.0e-5f && Val > Thresh)
							{
								const float R = Val / Thresh;
								if (R > DomRatio)
								{
									DomRatio = R;
									Code = Candidate;
								}
							}
						};
						CheckDom(DepthStepMm, 1.5f, 2);                           // Red = GeoCrack
						CheckDom(ExcessNormDeg, MaxAllowedNormalStepP95Deg, 3);   // Orange = Normal
						CheckDom(ExcessBc, MaxAllowedBaseColorStepP95, 4);        // Yellow = BaseColor/VT
						CheckDom(ExcessCs, MaxAllowedShadingStageStepP95, 5);     // Cyan = ContactShadow
						CheckDom(ExcessSss, MaxAllowedShadingStageStepP95, 6);    // Magenta = SSS
						CheckDom(ExcessSpec, MaxAllowedShadingStageStepP95, 7);   // Blue = Specular

						// Explicit severity precedence: 2(GeoCrack) > 3(Normal) > 4(BaseColor) > 5(ContactShadow) > 6(SSS) > 7(Specular) > 1(Clean) > 0(BG)
						auto AttrCodePriority = [](uint8 C) -> int32
						{
							switch (C)
							{
							case 2: return 7;
							case 3: return 6;
							case 4: return 5;
							case 5: return 4;
							case 6: return 3;
							case 7: return 2;
							case 1: return 1;
							default: return 0;
							}
						};
						auto MergeAttrCode = [&AttrCodePriority](uint8 Existing, uint8 Candidate) -> uint8
						{
							return (AttrCodePriority(Candidate) > AttrCodePriority(Existing)) ? Candidate : Existing;
						};
						ViewAttrCode[IdxA] = MergeAttrCode(ViewAttrCode[IdxA], Code);
						ViewAttrCode[IdxB] = MergeAttrCode(ViewAttrCode[IdxB], Code);
						if (Code > 1) ViewScoreSum += DomRatio;
					}
				}
			}

			const float ViewScore = (ViewBoundaryCount > 0 || ViewCrackCount > 0)
				? (ViewScoreSum + 0.001f * static_cast<float>(ViewBoundaryCount + ViewCrackCount))
				: 0.0f;
			if (ViewScore > BestViewStripScore || vIdx == 0)
			{
				BestViewStripScore = ViewScore;
				Report.WorstSeamViewName = SeamViews[vIdx].Name;
				BestStripAov = MoveTemp(CompAllAov);
				BestStripHdr = MoveTemp(HdrBaseline);
				BestStripAttrCode = MoveTemp(ViewAttrCode);
			}
		}

		// Optional LOD cross-LOD seam audit (runs AFTER Stage 2 so live PIE async lag is preserved untouched in Stage 2;
		// respects ULODSyncComponent CustomLODMapping, 8-LOD Face / 4-LOD Body 2:1 pairing, and driver->follower order).
		bool bAnyLodLostPairs = false;
		if (bAuditLods0To3 && WeakSkinnedA.IsValid() && WeakSkinnedB.IsValid())
		{
			const FSkeletalMeshRenderData* RDA = SkinnedA->GetSkeletalMeshRenderData();
			const FSkeletalMeshRenderData* RDB = SkinnedB->GetSkeletalMeshRenderData();
			if (RDA && RDB && RDA->LODRenderData.Num() > 0 && RDB->LODRenderData.Num() > 0)
			{
				const int32 NumLodsA = RDA->LODRenderData.Num();
				const int32 NumLodsB = RDB->LODRenderData.Num();
				const int32 PrevForcedA = SeamDiffInternal::GetRawForcedLodModel(SkinnedA);
				const int32 PrevForcedB = SeamDiffInternal::GetRawForcedLodModel(SkinnedB);
				const int32 PrevPredictedA = SkinnedA->GetPredictedLODLevel();
				const int32 PrevPredictedB = SkinnedB->GetPredictedLODLevel();
				const bool bPrevOverrideMinLodA = SkinnedA->bOverrideMinLod;
				const int32 PrevMinLodModelA = SkinnedA->MinLodModel;
				const bool bPrevOverrideMinLodB = SkinnedB->bOverrideMinLod;
				const int32 PrevMinLodModelB = SkinnedB->MinLodModel;
				ULODSyncComponent* LodSync = WeakTopLodSync.Get();
				const int32 PrevLodSyncForced = LodSync ? LodSync->ForcedLOD : -1;

				// Snapshot live PIE ComponentSpaceTransforms & ValidMeshPoseTransforms masks so restoring after the
				// LOD sweep preserves PIE's exact pose and follower bone-validity mask in both Editor and !WITH_EDITOR builds.
				const TArray<FTransform> SavedPieTransformsA = (bIsGameWorld && SkelA && SeamDiffInternal::FSkinnedMeshProtectedAccessor::ReadAreBoneTransformsValid(SkelA))
					? SkelA->GetComponentSpaceTransforms() : TArray<FTransform>();
				const TArray<FTransform> SavedPieTransformsB = (bIsGameWorld && SkelB && SeamDiffInternal::FSkinnedMeshProtectedAccessor::ReadAreBoneTransformsValid(SkelB))
					? SkelB->GetComponentSpaceTransforms() : TArray<FTransform>();
				TBitArray<> SavedPieValidMaskA, SavedPieValidMaskB;
				bool bSavedPieMaskUpToDateA = false, bSavedPieHasValidA = false;
				bool bSavedPieMaskUpToDateB = false, bSavedPieHasValidB = false;
				if (bIsGameWorld && SkelA)
				{
					static_cast<const SeamDiffInternal::FSkinnedMeshProtectedAccessor*>(static_cast<const USkinnedMeshComponent*>(SkelA))
						->SnapshotBoneTransformValidity(SavedPieValidMaskA, bSavedPieMaskUpToDateA, bSavedPieHasValidA);
				}
				if (bIsGameWorld && SkelB)
				{
					static_cast<const SeamDiffInternal::FSkinnedMeshProtectedAccessor*>(static_cast<const USkinnedMeshComponent*>(SkelB))
						->SnapshotBoneTransformValidity(SavedPieValidMaskB, bSavedPieMaskUpToDateB, bSavedPieHasValidB);
				}

				auto RefreshPairInDependencyOrder = [&](int32 LodA, int32 LodB, bool bAllowTickAnim)
				{
					USkeletalMeshComponent* LiveFirst = bBDrivesA ? WeakSkelB.Get() : WeakSkelA.Get();
					USkeletalMeshComponent* LiveSecond = bBDrivesA ? WeakSkelA.Get() : WeakSkelB.Get();
					const int32 FirstLod = bBDrivesA ? LodB : LodA;
					const int32 SecondLod = bBDrivesA ? LodA : LodB;

					FSkeletalAuditGuardOptions LodTickOpts;
					LodTickOpts.bEnableEditorAnimation = bAllowTickAnim;
					LodTickOpts.bSuppressNotifies = true;
					LodTickOpts.bDisableURO = bAllowTickAnim;
					LodTickOpts.bUnpauseAnims = bAllowTickAnim;
					LodTickOpts.bForceAlwaysTickPose = bAllowTickAnim;
					LodTickOpts.bForceEnableAnimation = false;
					// Always attach guards even when bAllowTickAnim==false (PIE) so RefreshBoneTransforms() and
					// FinalizeBoneTransformsAndRefreshFollowers() never dispatch unsuppressed AnimNotifies!
					FScopedSkeletalAuditGuard GuardFirst(LiveFirst, LodTickOpts);
					FScopedSkeletalAuditGuard GuardSecond((LiveSecond != LiveFirst) ? LiveSecond : nullptr, LodTickOpts);

					if (IsValid(LiveFirst))
					{
						LiveFirst->RecalcRequiredBones(FirstLod);
						if (bAllowTickAnim) LiveFirst->TickAnimation(0.0f, false);
						LiveFirst->RefreshBoneTransforms();
						FinalizeBoneTransformsAndRefreshFollowers(LiveFirst, /*bMarkRenderDirty=*/true);
					}
					// Re-fetch LiveSecond from weak pointer after LiveFirst evaluation/finalization.
					LiveSecond = bBDrivesA ? WeakSkelA.Get() : WeakSkelB.Get();
					if (IsValid(LiveSecond))
					{
						LiveSecond->RecalcRequiredBones(SecondLod);
						if (bAllowTickAnim) LiveSecond->TickAnimation(0.0f, false);
						LiveSecond->RefreshBoneTransforms();
						FinalizeBoneTransformsAndRefreshFollowers(LiveSecond, /*bMarkRenderDirty=*/true);
					}
				};

				ON_SCOPE_EXIT
				{
					USkinnedMeshComponent* LiveA = WeakSkinnedA.Get();
					USkinnedMeshComponent* LiveB = WeakSkinnedB.Get();
					ULODSyncComponent* LiveLodSync = WeakTopLodSync.Get();
					if (IsValid(LiveA))
					{
						LiveA->bOverrideMinLod = bPrevOverrideMinLodA;
						LiveA->MinLodModel = PrevMinLodModelA;
					}
					if (IsValid(LiveB))
					{
						LiveB->bOverrideMinLod = bPrevOverrideMinLodB;
						LiveB->MinLodModel = PrevMinLodModelB;
					}
					if (IsValid(LiveLodSync))
					{
						LiveLodSync->ForcedLOD = PrevLodSyncForced;
						LiveLodSync->UpdateLOD();
						bModifiedTopLodSync = false;
					}
					const int32 RestoreLodA = FMath::Clamp((PrevForcedA > 0) ? (PrevForcedA - 1) : PrevPredictedA, 0, NumLodsA - 1);
					const int32 RestoreLodB = FMath::Clamp((PrevForcedB > 0) ? (PrevForcedB - 1) : PrevPredictedB, 0, NumLodsB - 1);
					if (IsValid(LiveA))
					{
						LiveA->SetForcedLOD(PrevForcedA);
						LiveA->SetPredictedLODLevel(RestoreLodA);
						LiveA->UpdateLODStatus();
						if (LiveA->IsRegistered()) LiveA->RecreateRenderState_Concurrent();
					}
					if (IsValid(LiveB))
					{
						LiveB->SetForcedLOD(PrevForcedB);
						LiveB->SetPredictedLODLevel(RestoreLodB);
						LiveB->UpdateLODStatus();
						if (LiveB->IsRegistered()) LiveB->RecreateRenderState_Concurrent();
					}
					if (!bIsGameWorld)
					{
						RefreshPairInDependencyOrder(RestoreLodA, RestoreLodB, /*bAllowTickAnim=*/true);
					}
					else
					{
						USkeletalMeshComponent* LiveSkelA = WeakSkelA.Get();
						USkeletalMeshComponent* LiveSkelB = WeakSkelB.Get();
						auto RestorePieSkelPose = [](
							USkeletalMeshComponent* LiveSkel,
							int32 RestoreLod,
							const TArray<FTransform>& SavedTransforms,
							const TBitArray<>& SavedValidMask,
							bool bSavedMaskUpToDate,
							bool bSavedHasValid)
						{
							if (!IsValid(LiveSkel)) return;
							LiveSkel->RecalcRequiredBones(RestoreLod);
							auto* Acc = static_cast<SeamDiffInternal::FSkinnedMeshProtectedAccessor*>(static_cast<USkinnedMeshComponent*>(LiveSkel));
#if WITH_EDITOR
							if (!LiveSkel->LeaderPoseComponent.IsValid() && SavedTransforms.Num() > 0 &&
								LiveSkel->GetEditableComponentSpaceTransforms().Num() == SavedTransforms.Num())
							{
								LiveSkel->GetEditableComponentSpaceTransforms() = SavedTransforms;
								LiveSkel->ApplyEditedComponentSpaceTransforms();
							}
							Acc->RestoreBoneTransformValidity(SavedValidMask, bSavedMaskUpToDate, bSavedHasValid);
							LiveSkel->RefreshFollowerComponents();
#else
							Acc->ApplySavedComponentSpaceTransformsNonEditor(SavedTransforms, SavedValidMask, bSavedMaskUpToDate, bSavedHasValid);
#endif
						};
						RestorePieSkelPose(LiveSkelA, RestoreLodA, SavedPieTransformsA, SavedPieValidMaskA, bSavedPieMaskUpToDateA, bSavedPieHasValidA);
						RestorePieSkelPose(LiveSkelB, RestoreLodB, SavedPieTransformsB, SavedPieValidMaskB, bSavedPieMaskUpToDateB, bSavedPieHasValidB);
					}
				};

				struct FLodAuditPair
				{
					int32 SyncLod = 0;
					int32 LodA = 0;
					int32 LodB = 0;
				};
				TArray<FLodAuditPair> Pairs;
				const FLODMappingData* CustomMapA = LodSync ? LodSync->CustomLODMapping.Find(ComponentA->GetFName()) : nullptr;
				const FLODMappingData* CustomMapB = LodSync ? LodSync->CustomLODMapping.Find(ComponentB->GetFName()) : nullptr;

				if (CustomMapA || CustomMapB)
				{
					const int32 MaxSync = FMath::Min(8, (LodSync && LodSync->NumLODs > 0) ? LodSync->NumLODs : FMath::Max(NumLodsA, NumLodsB));
					for (int32 s = 0; s < MaxSync; ++s)
					{
						const int32 LA = (CustomMapA && CustomMapA->Mapping.IsValidIndex(s))
							? FMath::Clamp(CustomMapA->Mapping[s], 0, NumLodsA - 1)
							: FMath::Clamp(s, 0, NumLodsA - 1);
						const int32 LB = (CustomMapB && CustomMapB->Mapping.IsValidIndex(s))
							? FMath::Clamp(CustomMapB->Mapping[s], 0, NumLodsB - 1)
							: FMath::Clamp(s, 0, NumLodsB - 1);
						Pairs.Add({ s, LA, LB });
					}
				}
				else if (NumLodsA >= 2 && NumLodsB == NumLodsA * 2)
				{
					// MetaHuman 4-LOD Body / 8-LOD Face: BodyLOD = FaceLOD / 2
					const int32 MaxFace = FMath::Min(8, NumLodsB);
					for (int32 FaceL = 0; FaceL < MaxFace; ++FaceL)
					{
						Pairs.Add({ FaceL, FMath::Clamp(FaceL / 2, 0, NumLodsA - 1), FaceL });
					}
				}
				else if (NumLodsB >= 2 && NumLodsA == NumLodsB * 2)
				{
					const int32 MaxFace = FMath::Min(8, NumLodsA);
					for (int32 FaceL = 0; FaceL < MaxFace; ++FaceL)
					{
						Pairs.Add({ FaceL, FaceL, FMath::Clamp(FaceL / 2, 0, NumLodsB - 1) });
					}
				}
				else
				{
					const int32 MaxLod = FMath::Min3(3, NumLodsA - 1, NumLodsB - 1);
					for (int32 LodIdx = 0; LodIdx <= MaxLod; ++LodIdx)
					{
						Pairs.Add({ LodIdx, LodIdx, LodIdx });
					}
				}

				const FVector WarmCamLoc = Report.SeamCentroidWorld + FVector(0.0, 90.0, 0.0);
				const FRotator WarmCamRot = (Report.SeamCentroidWorld - WarmCamLoc).Rotation();
				float WorstLodSevScore = -1.0f;

				SkinnedA->bOverrideMinLod = true;
				SkinnedA->MinLodModel = 0;
				SkinnedB->bOverrideMinLod = true;
				SkinnedB->MinLodModel = 0;

				double Lod0SeamSpanCm = ActiveAudit.SeamBounds.IsValid ? ActiveAudit.SeamBounds.GetSize().GetMax() : 0.0;
				for (int32 PairIdx = 0; PairIdx < Pairs.Num(); ++PairIdx)
				{
					if (!WeakSkinnedA.IsValid() || !WeakSkinnedB.IsValid()) break;
					const FLodAuditPair& Pair = Pairs[PairIdx];
					if (ULODSyncComponent* LiveLodSync = WeakTopLodSync.Get(); IsValid(LiveLodSync))
					{
						LiveLodSync->ForcedLOD = Pair.SyncLod;
						bModifiedTopLodSync = true;
					}
					SkinnedA->SetForcedLOD(Pair.LodA + 1);
					SkinnedB->SetForcedLOD(Pair.LodB + 1);
					SkinnedA->SetPredictedLODLevel(Pair.LodA);
					SkinnedB->SetPredictedLODLevel(Pair.LodB);
					SkinnedA->UpdateLODStatus();
					SkinnedB->UpdateLODStatus();
					SkinnedA->RecreateRenderState_Concurrent();
					SkinnedB->RecreateRenderState_Concurrent();
					// Evaluate RequiredBones + RefreshBoneTransforms in driver->follower order; skip TickAnimation in PIE
					// so live game-world AnimInstances / Blueprint updates aren't re-entered at dt=0.
					RefreshPairInDependencyOrder(Pair.LodA, Pair.LodB, /*bAllowTickAnim=*/!bIsGameWorld);
					if (!WeakCompA.IsValid() || !WeakCompB.IsValid()) break;

					Session.InvalidateComponentCache();
					Session.PrepareFrameForComponents(BothComps);
					if (Session.HasHardwareRhi())
					{
						FAovFrame LodWarmAov;
						Session.CaptureAovFrame(BothComps, WarmCamLoc, WarmCamRot, true, 60.0f, false, false, LodWarmAov);
					}

					const FActualGpuMeshReadbackData* LodGA = nullptr;
					const FActualGpuMeshReadbackData* LodGB = nullptr;
					if (bDispatchBFirst)
					{
						LodGB = Session.GetOrReadGeometry(ComponentB);
						LodGA = Session.GetOrReadGeometry(ComponentA);
					}
					else
					{
						LodGA = Session.GetOrReadGeometry(ComponentA);
						LodGB = Session.GetOrReadGeometry(ComponentB);
					}
					if (LodGA && LodGB)
					{
						const FPairedSeamAudit LodAudit = AuditPairedSeamGeometry(*LodGA, *LodGB, SeamPairMaxSearchMm);
						if (PairIdx == 0 && LodAudit.SeamBounds.IsValid)
						{
							Lod0SeamSpanCm = LodAudit.SeamBounds.GetSize().GetMax();
						}
						FModularSeamLodMetric LM;
						LM.LodIndex = Pair.SyncLod;
						LM.PairedVertexCount = LodAudit.PairedCount;
						LM.PositionGapP50Mm = LodAudit.GapP50Mm;
						LM.PositionGapP95Mm = LodAudit.GapP95Mm;
						LM.PositionGapMaxMm = LodAudit.GapMaxMm;
						LM.NormalDivergenceP95Deg = LodAudit.NormP95Deg;
						LM.NormalDivergenceMaxDeg = LodAudit.NormMaxDeg;
						LM.TangentDivergenceP95Deg = LodAudit.TanP95Deg;
						Report.LodMetrics.Add(LM);

						const bool bLodSpanCollapsed = (PairIdx > 0 && Lod0SeamSpanCm > 4.0 &&
							(!LodAudit.SeamBounds.IsValid || LodAudit.SeamBounds.GetSize().GetMax() < Lod0SeamSpanCm * 0.60));
						const bool bLodLostAllPairs = (Report.PairedSeamVertexCount > 0 && (LM.PairedVertexCount == 0 || bLodSpanCollapsed));
						if (bLodLostAllPairs)
						{
							bAnyLodLostPairs = true;
						}
						Report.WorstLodPositionGapP95Mm = FMath::Max(Report.WorstLodPositionGapP95Mm, LM.PositionGapP95Mm);
						Report.WorstLodNormalDivergenceP95Deg = FMath::Max(Report.WorstLodNormalDivergenceP95Deg, LM.NormalDivergenceP95Deg);
						const float LodSev = bLodLostAllPairs
							? 1.0e6f
							: (LM.PositionGapP95Mm * 10.0f + LM.NormalDivergenceP95Deg);
						if (PairIdx == 0 || LodSev > WorstLodSevScore)
						{
							WorstLodSevScore = LodSev;
							Report.WorstLodIndex = LM.LodIndex;
						}
					}
				}
			}
		}

		// Aggregate percentiles across all seam views
		if (AllDepthStepsMm.Num() > 0)
		{
			AllDepthStepsMm.Sort();
			Report.AovDepthStepP95Mm = QuantileSorted(AllDepthStepsMm, 0.95f);
		}
		if (AllNormalStepsDeg.Num() > 0)
		{
			AllNormalStepsDeg.Sort();
			Report.AovNormalStepP95Deg = QuantileSorted(AllNormalStepsDeg, 0.95f);
		}
		if (AllBaseColorSteps.Num() > 0)
		{
			AllBaseColorSteps.Sort();
			Report.BaseColorStepP95 = QuantileSorted(AllBaseColorSteps, 0.95f);
		}
		if (SignedLumaBiasCount > 0)
		{
			Report.BaseColorSignedLumaBias = static_cast<float>(SignedLumaBiasSum / static_cast<double>(SignedLumaBiasCount));
		}
		if (AllLitSteps.Num() > 0)
		{
			AllLitSteps.Sort();
			Report.LitBaselineStepP95 = QuantileSorted(AllLitSteps, 0.95f);
		}
		if (AllCsContribs.Num() > 0)
		{
			AllCsContribs.Sort();
			Report.ContactShadowContributionP95 = QuantileSorted(AllCsContribs, 0.95f);
		}
		if (AllSssContribs.Num() > 0)
		{
			AllSssContribs.Sort();
			Report.SssContributionP95 = QuantileSorted(AllSssContribs, 0.95f);
		}
		if (AllSpecContribs.Num() > 0)
		{
			AllSpecContribs.Sort();
			Report.SpecularContributionP95 = QuantileSorted(AllSpecContribs, 0.95f);
		}

		// Root-cause classification (ordered from highest structural precedence to shading stages)
		if (Report.MaxSharedBoneDeltaMm > 0.5f || Report.MaxSharedBoneRotDeltaDeg > 0.5f)
		{
			Report.FailureCodes.Add(TEXT("SEAM_POSE_OR_BONE_DESYNC"));
		}
		const bool bHasAovCrack = Report.bUsedHardwareRhi
			? (Report.BackgroundCrackPixelCount > 0 || Report.AovDepthStepP95Mm > 1.5f)
			: (Report.AovDepthStepP95Mm > 2.0f);
		if (Report.VramPositionGapP95Mm > MaxAllowedGapP95Mm || bHasAovCrack)
		{
			Report.FailureCodes.Add(TEXT("SEAM_GEOMETRY_CRACK"));
		}
		const bool bHasLodGapDivergence = (Report.LodMetrics.Num() > 1 && Report.WorstLodPositionGapP95Mm > FMath::Max(MaxAllowedGapP95Mm, 1.0f));
		const bool bHasLodNormDivergence = (Report.LodMetrics.Num() > 1 &&
			Report.WorstLodNormalDivergenceP95Deg > FMath::Max(MaxAllowedNormalStepP95Deg, 12.0f) &&
			(!Report.bUsedHardwareRhi || Report.WorstLodNormalDivergenceP95Deg > 30.0f || Report.AovNormalStepP95Deg > MaxAllowedNormalStepP95Deg));
		if (bHasLodGapDivergence || bHasLodNormDivergence || bAnyLodLostPairs)
		{
			Report.FailureCodes.Add(TEXT("SEAM_LOD_TOPOLOGY_DIVERGENCE"));
		}
		// Under live GPU RHI, AovNormalStepP95Deg measures the actual post-normal-map WorldNormal pixel discontinuity
		// (so baked LOD compensation normal maps like MetaHuman T_BakedNormal_LOD3 that intentionally cancel raw vertex
		// offsets produce clean pixel normals without false-failing); under -NullRHI check raw vertex normals too.
		const bool bNormalStepFailed = Report.bUsedHardwareRhi
			? (Report.AovNormalStepP95Deg > MaxAllowedNormalStepP95Deg)
			: (Report.VramNormalDivergenceP95Deg > MaxAllowedNormalStepP95Deg || Report.AovNormalStepP95Deg > MaxAllowedNormalStepP95Deg);
		if (bNormalStepFailed)
		{
			Report.FailureCodes.Add(TEXT("SEAM_NORMAL_DISCONTINUITY"));
		}
		// Only flag tangent-frame twist as a failure when it actually produces a world-space G-Buffer normal discontinuity
		// (opposite-U UV layouts whose baked normal maps match each tangent basis still produce seamless world normals).
		if (Report.VramTangentDivergenceP95Deg > 20.0f && Report.AovNormalStepP95Deg > MaxAllowedNormalStepP95Deg)
		{
			Report.FailureCodes.Add(TEXT("SEAM_TANGENT_FRAME_TWIST"));
		}
		if (Report.PairedSeamVertexCount > 0 && Report.TotalBoundaryPixelCount == 0 && Report.BackgroundCrackPixelCount == 0)
		{
			Report.FailureCodes.Add(TEXT("SEAM_NO_VISIBLE_BOUNDARY_PIXELS"));
		}
		if (Report.bUsedHardwareRhi && Report.BaseColorStepP95 > MaxAllowedBaseColorStepP95)
		{
			Report.FailureCodes.Add(TEXT("SEAM_BASECOLOR_OR_VT_MISMATCH"));
		}
		if (Report.bUsedHardwareRhi && Report.ContactShadowContributionP95 > MaxAllowedShadingStageStepP95)
		{
			Report.FailureCodes.Add(TEXT("SEAM_CONTACT_SHADOW_LINE"));
		}
		if ((Report.bUsedHardwareRhi && Report.SssContributionP95 > MaxAllowedShadingStageStepP95) || !Report.bSubsurfaceProfilesMatch)
		{
			Report.FailureCodes.Add(TEXT("SEAM_SSS_PROFILE_OR_BLEED"));
		}
		if (Report.bUsedHardwareRhi && Report.SpecularContributionP95 > MaxAllowedShadingStageStepP95)
		{
			Report.FailureCodes.Add(TEXT("SEAM_SPECULAR_ROUGHNESS_STEP"));
		}

		Report.bPassed = (Report.PairedSeamVertexCount > 0 && Report.FailureCodes.Num() == 0);
		if (Report.PairedSeamVertexCount == 0 && Report.FailureCodes.Num() == 0)
		{
			Report.FailureCodes.Add(TEXT("SEAM_NO_PAIRED_BOUNDARY_VERTICES"));
		}
		Report.PrimarySeamCause = (Report.FailureCodes.Num() > 0) ? Report.FailureCodes[0] : TEXT("NONE");

		if (!OptionalDiagnosticStripPngPath.IsEmpty() && BestStripAov.Width > 0)
		{
			const FString Footer = FString::Printf(
				TEXT("SEAM DIFF [%s]: %s | Gap=%.2fmm Nrm=%.1fdeg Tan=%.1fdeg | BC=%.3f CS=%.3f SSS=%.3f Spec=%.3f | Bone=%.2fmm WorstL%d"),
				*Report.WorstSeamViewName,
				Report.bPassed ? TEXT("PASS") : *Report.PrimarySeamCause,
				Report.VramPositionGapP95Mm,
				Report.bUsedHardwareRhi ? Report.AovNormalStepP95Deg : FMath::Max(Report.VramNormalDivergenceP95Deg, Report.AovNormalStepP95Deg),
				Report.VramTangentDivergenceP95Deg,
				Report.BaseColorStepP95,
				Report.ContactShadowContributionP95,
				Report.SssContributionP95,
				Report.SpecularContributionP95,
				Report.MaxSharedBoneDeltaMm,
				Report.WorstLodIndex);

			if (ComposeSeamDifferentialStripPng(
				OptionalDiagnosticStripPngPath,
				BestStripAov,
				BestStripHdr,
				BestStripAttrCode,
				Footer))
			{
				Report.DiagnosticStripPngPath = FPaths::ConvertRelativePathToFull(OptionalDiagnosticStripPngPath);
			}
		}

		const FString JoinedFailures = Report.FailureCodes.Num() > 0 ? FString::Join(Report.FailureCodes, TEXT(",")) : TEXT("NONE");
		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — SeamDiff] %s <-> %s (%s, RHI=%s, Paired=%d, Views=%d) | Causes=[%s] | VRAM: GapP95=%.2fmm(Max=%.2fmm) NrmP95=%.1fdeg TanP95=%.1fdeg BoneDelta=%.2fmm | AOV: Cracks=%d DepthP95=%.2fmm NrmP95=%.1fdeg BC=%.3f(Bias=%+.3f) Lit=%.3f CS=%.3f SSS=%.3f Spec=%.3f | SSS=[%s vs %s] CS=[%d/%d] VT=[%d/%d] WorstLOD=L%d(Gap=%.2fmm,Nrm=%.1fdeg)"),
			*Report.ComponentAName,
			*Report.ComponentBName,
			Report.bPassed ? TEXT("PASS") : *Report.PrimarySeamCause,
			Report.bUsedHardwareRhi ? TEXT("GPU") : TEXT("CPU"),
			Report.PairedSeamVertexCount,
			Report.EvaluatedViewCount,
			*JoinedFailures,
			Report.VramPositionGapP95Mm,
			Report.VramPositionGapMaxMm,
			Report.VramNormalDivergenceP95Deg,
			Report.VramTangentDivergenceP95Deg,
			Report.MaxSharedBoneDeltaMm,
			Report.BackgroundCrackPixelCount,
			Report.AovDepthStepP95Mm,
			Report.AovNormalStepP95Deg,
			Report.BaseColorStepP95,
			Report.BaseColorSignedLumaBias,
			Report.LitBaselineStepP95,
			Report.ContactShadowContributionP95,
			Report.SssContributionP95,
			Report.SpecularContributionP95,
			*Report.SubsurfaceProfileNameA,
			*Report.SubsurfaceProfileNameB,
			Report.bComponentACastsContactShadow ? 1 : 0,
			Report.bComponentBCastsContactShadow ? 1 : 0,
			Report.bComponentAUsesVirtualTextures ? 1 : 0,
			Report.bComponentBUsesVirtualTextures ? 1 : 0,
			Report.WorstLodIndex,
			Report.WorstLodPositionGapP95Mm,
			Report.WorstLodNormalDivergenceP95Deg);

		return Report;
	}

	FModularSeamFixReport AutoFixModularCharacterSeams(
		USkeletalMeshComponent* BodyComponent,
		USkeletalMeshComponent* FaceComponent,
		bool bWeldGeometryAndNormalsAcrossLods,
		bool bCopySeamSkinWeights,
		bool bDisableContactShadows,
		bool bSyncTickGroupAndDisableURO,
		bool bUnifySubsurfaceProfile,
		float SeamPairMaxSearchMm,
		float PositionFeatherRadiusCm,
		bool bSaveModifiedAssets)
	{
		FModularSeamFixReport Report;
		if (!BodyComponent || !FaceComponent)
		{
			Report.SummaryLog = TEXT("[AgentDataOptics — SeamFix] Failed: BodyComponent or FaceComponent is null.");
			return Report;
		}
		if (BodyComponent == FaceComponent)
		{
			Report.SummaryLog = TEXT("[AgentDataOptics — SeamFix] Failed: BodyComponent and FaceComponent must be distinct components.");
			return Report;
		}

		// 1. Runtime shading & synchronization hardening
		if (bDisableContactShadows)
		{
			BodyComponent->bCastContactShadow = false;
			FaceComponent->bCastContactShadow = false;
			BodyComponent->MarkRenderStateDirty();
			FaceComponent->MarkRenderStateDirty();
			Report.bDisabledContactShadows = true;
		}

		if (bSyncTickGroupAndDisableURO)
		{
			BodyComponent->bEnableUpdateRateOptimizations = false;
			FaceComponent->bEnableUpdateRateOptimizations = false;
			FaceComponent->SetTickGroup(TG_PostPhysics);
			FaceComponent->AddTickPrerequisiteComponent(BodyComponent);
			Report.bSyncedTickGroupAndDisabledURO = true;
		}

#if WITH_EDITOR
		TArray<UMaterialInstanceConstant*> ModifiedBodyMics;
#endif
		if (bUnifySubsurfaceProfile)
		{
			auto FindSkinMatSlot = [](USkeletalMeshComponent* Comp, int32& OutSlot) -> UMaterialInterface*
			{
				OutSlot = INDEX_NONE;
				UMaterialInterface* Best = nullptr;
				int32 BestScore = -100;
				const TArray<FName> SlotNames = Comp->GetMaterialSlotNames();
				for (int32 m = 0; m < Comp->GetNumMaterials(); ++m)
				{
					UMaterialInterface* Mat = Comp->GetMaterial(m);
					if (!Mat) continue;
					const FString SlotStr = SlotNames.IsValidIndex(m) ? SlotNames[m].ToString() : FString();
					const UMaterialInstanceDynamic* AsMid = Cast<UMaterialInstanceDynamic>(Mat);
					const FString ParentStr = (AsMid && AsMid->Parent) ? AsMid->Parent->GetName() : FString();
					const FString N = (SlotStr + TEXT("_") + Mat->GetName() + TEXT("_") + ParentStr).ToLower();
					int32 Score = 0;
					if (!SeamDiffInternal::IsSkinMaterialSlotName(SlotStr) ||
						!SeamDiffInternal::IsSkinMaterialSlotName(Mat->GetName()) ||
						(!ParentStr.IsEmpty() && !SeamDiffInternal::IsSkinMaterialSlotName(ParentStr)))
					{
						Score -= 50;
					}
					if (N.Contains(TEXT("skin")) || N.Contains(TEXT("body")) || N.Contains(TEXT("head")) || N.Contains(TEXT("face")))
					{
						Score += 20;
					}
					if (N.Contains(TEXT("lod0")) || N.Contains(TEXT("lod1")))
					{
						Score += 5;
					}
					if (Mat->GetSubsurfaceProfile_Internal() != nullptr) Score += 10;
					if (Score > BestScore)
					{
						BestScore = Score;
						Best = Mat;
						OutSlot = m;
					}
				}
				return Best;
			};

			int32 BodySkinSlot = INDEX_NONE, FaceSkinSlot = INDEX_NONE;
			UMaterialInterface* BodySkinMat = FindSkinMatSlot(BodyComponent, BodySkinSlot);
			UMaterialInterface* FaceSkinMat = FindSkinMatSlot(FaceComponent, FaceSkinSlot);
			USubsurfaceProfile* FaceSsp = FaceSkinMat ? FaceSkinMat->GetSubsurfaceProfile_Internal() : nullptr;

			if (FaceSsp)
			{
#if WITH_EDITOR
				TArray<UMaterialInstanceConstant*> BodySkinMics;
#endif
				TArray<UMaterialInstanceDynamic*> BodySkinMids;
				const int32 NumBodyMats = BodyComponent->GetNumMaterials();
				const TArray<FName> BodySlotNames = BodyComponent->GetMaterialSlotNames();
				for (int32 m = 0; m < NumBodyMats; ++m)
				{
					UMaterialInterface* Mat = BodyComponent->GetMaterial(m);
					if (!Mat) continue;
					const FString SlotStr = BodySlotNames.IsValidIndex(m) ? BodySlotNames[m].ToString() : FString();
					const bool bIsPrimaryBodySlot = (m == BodySkinSlot);
					const UMaterialInstanceDynamic* AsMid = Cast<UMaterialInstanceDynamic>(Mat);
					const FString ParentName = (AsMid && AsMid->Parent) ? AsMid->Parent->GetName() : FString();
					if (!bIsPrimaryBodySlot &&
						(!SeamDiffInternal::IsSkinMaterialSlotName(SlotStr) ||
						 !SeamDiffInternal::IsSkinMaterialSlotName(Mat->GetName()) ||
						 (!ParentName.IsEmpty() && !SeamDiffInternal::IsSkinMaterialSlotName(ParentName))))
					{
						continue;
					}
					if (UMaterialInstanceDynamic* BodyMid = Cast<UMaterialInstanceDynamic>(Mat))
					{
						BodySkinMids.AddUnique(BodyMid);
					}
#if WITH_EDITOR
					if (UMaterialInstanceConstant* UnwrappedMic = SeamDiffInternal::ResolveEditableSkinMic(Mat))
					{
						if (bIsPrimaryBodySlot || SeamDiffInternal::IsSkinMaterialSlotName(UnwrappedMic->GetName()))
						{
							BodySkinMics.AddUnique(UnwrappedMic);
						}
					}
#endif
				}
#if WITH_EDITOR
				if (USkeletalMesh* BodySkelForSss = BodyComponent->GetSkeletalMeshAsset())
				{
					for (const FSkeletalMaterial& SM : BodySkelForSss->GetMaterials())
					{
						if (!SeamDiffInternal::IsSkinMaterialSlotName(SM.MaterialSlotName.ToString())) continue;
						if (UMaterialInstanceConstant* Mic = SeamDiffInternal::ResolveEditableSkinMic(SM.MaterialInterface))
						{
							if (SeamDiffInternal::IsSkinMaterialSlotName(Mic->GetName()))
							{
								BodySkinMics.AddUnique(Mic);
							}
						}
					}
				}
#endif

				bool bAnyUpdated = false;
				bool bAnyMatched = false;
#if WITH_EDITOR
				if (GIsEditor || IsRunningCommandlet())
				{
					for (UMaterialInstanceConstant* BodyMic : BodySkinMics)
					{
						if (BodyMic->GetSubsurfaceProfile_Internal() == FaceSsp)
						{
							bAnyMatched = true;
							continue;
						}
						if (BodyMic->GetEditorOnlyData() == nullptr)
						{
							continue;
						}
						BodyMic->Modify();
						BodyMic->bOverrideSubsurfaceProfile = true;
						BodyMic->SubsurfaceProfile = FaceSsp;
						BodyMic->PostEditChange();
						BodyMic->MarkPackageDirty();
						ModifiedBodyMics.AddUnique(BodyMic);
						bAnyUpdated = true;
					}
				}
#endif
				for (UMaterialInstanceDynamic* BodyMid : BodySkinMids)
				{
					if (BodyMid->GetSubsurfaceProfile_Internal() == FaceSsp)
					{
						bAnyMatched = true;
						continue;
					}
					BodyMid->bOverrideSubsurfaceProfile = true;
					BodyMid->SubsurfaceProfile = FaceSsp;
#if WITH_EDITOR
					if (GIsEditor || IsRunningCommandlet())
					{
						BodyMid->PostEditChange();
					}
					else
					{
						SeamDiffInternal::FMaterialInstanceProtectedAccessor::ReinitRuntimeResources(BodyMid);
					}
#else
					SeamDiffInternal::FMaterialInstanceProtectedAccessor::ReinitRuntimeResources(BodyMid);
#endif
					bAnyUpdated = true;
				}
				if (bAnyUpdated)
				{
					BodyComponent->MarkRenderStateDirty();
				}
				if (bAnyUpdated || bAnyMatched || (BodySkinMat && BodySkinMat->GetSubsurfaceProfile_Internal() == FaceSsp))
				{
					Report.bUnifiedSubsurfaceProfile = true;
				}
			}
		}

		TArray<FString> FailedSaveAssets;
#if WITH_EDITOR
		auto SaveAssetPkg = [&FailedSaveAssets](UObject* Asset)
		{
			if (!SeamDiffInternal::CanSaveAssetToDisk(Asset)) return;
			UPackage* Pkg = Asset->GetOutermost();
			FString Filename;
			if (!FPackageName::TryConvertLongPackageNameToFilename(Pkg->GetName(), Filename, FPackageName::GetAssetPackageExtension()))
			{
				FailedSaveAssets.AddUnique(Asset->GetName());
				return;
			}
			FSavePackageArgs Args;
			Args.TopLevelFlags = RF_Public | RF_Standalone;
			if (!UPackage::SavePackage(Pkg, Asset, *Filename, Args))
			{
				FailedSaveAssets.AddUnique(Asset->GetName());
			}
		};

		// 2. Multi-LOD Cross-Mesh Seam Position + Shared Area-Weighted Smooth Normal + Skin-Weight Welding
		USkeletalMesh* BodyMesh = BodyComponent->GetSkeletalMeshAsset();
		USkeletalMesh* FaceMesh = FaceComponent->GetSkeletalMeshAsset();
		const bool bCanMutateBodyMesh = SeamDiffInternal::CanMutateAssetInMemory(BodyMesh);
		const bool bCanMutateFaceMesh = SeamDiffInternal::CanMutateAssetInMemory(FaceMesh);
		if ((bWeldGeometryAndNormalsAcrossLods || bCopySeamSkinWeights) && BodyMesh && FaceMesh && BodyMesh != FaceMesh && bCanMutateBodyMesh)
		{
			const double MaxSearchCm = static_cast<double>(FMath::Clamp(SeamPairMaxSearchMm, 2.0f, 80.0f)) * 0.1;
			const double MaxSearchSq = MaxSearchCm * MaxSearchCm;
			const double FeatherRadCm = static_cast<double>(FMath::Clamp(PositionFeatherRadiusCm, 0.0f, 12.0f));
			const double FeatherRadSq = FeatherRadCm * FeatherRadCm;

			// FMeshDescription positions are static bind pose: when FaceComponent is socket-attached to BodyComponent,
			// derive FaceToBody from BodyMesh's bind-pose bone matrix + socket offset so live animation never warps BodyMesh!
			// Compute bind bone CS safely for both raw bones and virtual bones (or uncached CachedComposedRefPoseMatrices).
			auto ComputeBindBoneCompSpace = [](const USkeletalMesh* Mesh, int32 BoneIdx) -> FTransform
			{
				if (!Mesh || BoneIdx == INDEX_NONE) return FTransform::Identity;
				const FReferenceSkeleton& Ref = Mesh->GetRefSkeleton();
				const TArray<FTransform>& LocalPose = Ref.GetRefBonePose();
				TArray<int32, TInlineAllocator<32>> Chain;
				int32 Cur = BoneIdx;
				int32 Guard = 0;
				while (Cur != INDEX_NONE && LocalPose.IsValidIndex(Cur) && Guard++ < 512)
				{
					Chain.Add(Cur);
					const int32 Parent = Ref.GetParentIndex(Cur);
					if (Parent == Cur) break;
					Cur = Parent;
				}
				FTransform Accum = FTransform::Identity;
				for (int32 k = Chain.Num() - 1; k >= 0; --k)
				{
					Accum = LocalPose[Chain[k]] * Accum;
				}
				return Accum;
			};

			FTransform FaceToBody;
			if (FaceComponent->GetAttachParent() == BodyComponent && !FaceComponent->GetAttachSocketName().IsNone())
			{
				const FName AttachSock = FaceComponent->GetAttachSocketName();
				FTransform SocketLocalXf = FTransform::Identity;
				int32 SocketBoneIdx = INDEX_NONE;
				int32 UnusedSockIdx = INDEX_NONE;
				if (BodyMesh->FindSocketInfo(AttachSock, SocketLocalXf, SocketBoneIdx, UnusedSockIdx) != nullptr && SocketBoneIdx != INDEX_NONE)
				{
					const FTransform BoneBindXf = ComputeBindBoneCompSpace(BodyMesh, SocketBoneIdx);
					FaceToBody = FaceComponent->GetRelativeTransform() * SocketLocalXf * BoneBindXf;
				}
				else
				{
					const int32 DirectBoneIdx = BodyMesh->GetRefSkeleton().FindBoneIndex(AttachSock);
					if (DirectBoneIdx != INDEX_NONE)
					{
						const FTransform BoneBindXf = ComputeBindBoneCompSpace(BodyMesh, DirectBoneIdx);
						FaceToBody = FaceComponent->GetRelativeTransform() * BoneBindXf;
					}
					else
					{
						FaceToBody = FaceComponent->GetComponentTransform().GetRelativeTransform(BodyComponent->GetComponentTransform());
					}
				}
			}
			else
			{
				FaceToBody = FaceComponent->GetComponentTransform().GetRelativeTransform(BodyComponent->GetComponentTransform());
			}
			const FTransform BodyToFace = FaceToBody.Inverse();
			const FMatrix FaceToBodyNormalMat = FaceToBody.ToMatrixWithScale().Inverse().GetTransposed();
			const FMatrix BodyToFaceNormalMat = BodyToFace.ToMatrixWithScale().Inverse().GetTransposed();

			const int32 BodyLodNum = BodyMesh->GetLODNum();
			const int32 FaceLodNum = FaceMesh->GetLODNum();
			// Respect ULODSyncComponent::CustomLODMapping when present (e.g. after AutoFixMetaHumanBreastLodParity
			// clamps Body to [0,0,1,1,1,1,1,1] against 8 Face LODs); otherwise fall back to 2:1 MetaHuman or 1:1 pairing.
			TMap<int32, TArray<int32>> BodyLodToFaceLods;
			ULODSyncComponent* FixLodSync = BodyComponent->GetOwner() ? BodyComponent->GetOwner()->FindComponentByClass<ULODSyncComponent>() : nullptr;
			if (!FixLodSync && FaceComponent->GetOwner())
			{
				FixLodSync = FaceComponent->GetOwner()->FindComponentByClass<ULODSyncComponent>();
			}
			const FLODMappingData* CustomBodyMap = FixLodSync ? FixLodSync->CustomLODMapping.Find(BodyComponent->GetFName()) : nullptr;
			const FLODMappingData* CustomFaceMap = FixLodSync ? FixLodSync->CustomLODMapping.Find(FaceComponent->GetFName()) : nullptr;
			if (CustomBodyMap || CustomFaceMap)
			{
				const int32 MaxSync = FMath::Min(8, (FixLodSync && FixLodSync->NumLODs > 0) ? FixLodSync->NumLODs : FMath::Max(BodyLodNum, FaceLodNum));
				for (int32 s = 0; s < MaxSync; ++s)
				{
					const int32 BL = (CustomBodyMap && CustomBodyMap->Mapping.IsValidIndex(s))
						? FMath::Clamp(CustomBodyMap->Mapping[s], 0, BodyLodNum - 1)
						: FMath::Clamp(s, 0, BodyLodNum - 1);
					const int32 FL = (CustomFaceMap && CustomFaceMap->Mapping.IsValidIndex(s))
						? FMath::Clamp(CustomFaceMap->Mapping[s], 0, FaceLodNum - 1)
						: FMath::Clamp(s, 0, FaceLodNum - 1);
					BodyLodToFaceLods.FindOrAdd(BL).AddUnique(FL);
				}
			}
			else if (BodyLodNum >= 2 && FaceLodNum == BodyLodNum * 2)
			{
				const int32 MaxB = FMath::Min(4, BodyLodNum);
				for (int32 BL = 0; BL < MaxB; ++BL)
				{
					TArray<int32>& Mapped = BodyLodToFaceLods.FindOrAdd(BL);
					Mapped.AddUnique(BL * 2);
					if (BL * 2 + 1 < FaceLodNum) Mapped.AddUnique(BL * 2 + 1);
				}
			}
			else
			{
				const int32 MaxB = FMath::Min3(4, BodyLodNum, FaceLodNum);
				for (int32 BL = 0; BL < MaxB; ++BL)
				{
					BodyLodToFaceLods.FindOrAdd(BL).AddUnique(BL);
				}
			}
			TArray<int32> SortedBodyLods;
			BodyLodToFaceLods.GetKeys(SortedBodyLods);
			SortedBodyLods.Sort();

			bool bModifiedBody = false;
			bool bModifiedFace = false;

			struct FMeshBoundaryInfo
			{
				TMap<FVertexID, int32> VertToWeld;
				TArray<TArray<FVertexID>> WeldToVerts;
				TArray<FVector> WeldPosBodySpace;
				TSet<int32> BoundaryWeldIds;
			};

			auto ExtractBoundaryInfo = [](const FMeshDescription& MD, const FTransform& ToBodySpace, FMeshBoundaryInfo& Out)
			{
				const TVertexAttributesConstRef<FVector3f> PosAttr = MD.GetVertexPositions();
				constexpr double WeldTolCm = 0.015; // 0.15 mm 27-neighbor UV-split welding
				constexpr double WeldTolSq = WeldTolCm * WeldTolCm;
				constexpr double InvCell = 1.0 / WeldTolCm;
				TMap<FIntVector, TArray<int32, TInlineAllocator<4>>> CellToWelds;
				for (const FVertexID VID : MD.Vertices().GetElementIDs())
				{
					const FVector P = ToBodySpace.TransformPosition(FVector(PosAttr[VID]));
					const FIntVector Base(
						FMath::FloorToInt(P.X * InvCell),
						FMath::FloorToInt(P.Y * InvCell),
						FMath::FloorToInt(P.Z * InvCell));
					int32 WeldId = INDEX_NONE;
					for (int32 dz = -1; dz <= 1 && WeldId == INDEX_NONE; ++dz)
					{
						for (int32 dy = -1; dy <= 1 && WeldId == INDEX_NONE; ++dy)
						{
							for (int32 dx = -1; dx <= 1 && WeldId == INDEX_NONE; ++dx)
							{
								if (const TArray<int32, TInlineAllocator<4>>* Bucket = CellToWelds.Find(Base + FIntVector(dx, dy, dz)))
								{
									for (int32 Cand : *Bucket)
									{
										if (FVector::DistSquared(P, Out.WeldPosBodySpace[Cand]) <= WeldTolSq)
										{
											WeldId = Cand;
											break;
										}
									}
								}
							}
						}
					}
					if (WeldId == INDEX_NONE)
					{
						WeldId = Out.WeldToVerts.AddDefaulted();
						Out.WeldPosBodySpace.Add(P);
						CellToWelds.FindOrAdd(Base).Add(WeldId);
					}
					Out.VertToWeld.Add(VID, WeldId);
					Out.WeldToVerts[WeldId].Add(VID);
				}

				TMap<uint64, int32> EdgeCounts;
				auto AddEdge = [&](int32 W0, int32 W1)
				{
					if (W0 == W1) return;
					const uint32 Lo = static_cast<uint32>(FMath::Min(W0, W1));
					const uint32 Hi = static_cast<uint32>(FMath::Max(W0, W1));
					EdgeCounts.FindOrAdd((static_cast<uint64>(Lo) << 32) | static_cast<uint64>(Hi)) += 1;
				};
				for (const FTriangleID TID : MD.Triangles().GetElementIDs())
				{
					const TArrayView<const FVertexInstanceID> Insts = MD.GetTriangleVertexInstances(TID);
					if (Insts.Num() != 3) continue;
					const int32 W0 = Out.VertToWeld.FindRef(MD.GetVertexInstanceVertex(Insts[0]));
					const int32 W1 = Out.VertToWeld.FindRef(MD.GetVertexInstanceVertex(Insts[1]));
					const int32 W2 = Out.VertToWeld.FindRef(MD.GetVertexInstanceVertex(Insts[2]));
					AddEdge(W0, W1);
					AddEdge(W1, W2);
					AddEdge(W2, W0);
				}
				for (const auto& KV : EdgeCounts)
				{
					if (KV.Value == 1)
					{
						Out.BoundaryWeldIds.Add(static_cast<int32>(KV.Key >> 32));
						Out.BoundaryWeldIds.Add(static_cast<int32>(KV.Key & 0xFFFFFFFFu));
					}
				}
			};

			auto AccumulateAreaWeightedNormals = [](
				const FMeshDescription& MD,
				const FMeshBoundaryInfo& Info,
				const FTransform& ToBodySpace,
				const FMatrix& NormalToBodyMat,
				TArray<FVector>& OutWeldNormSums,
				TSet<FVertexInstanceID>* OutStaleOrInvertedInstances = nullptr)
			{
				OutWeldNormSums.Init(FVector::ZeroVector, Info.WeldToVerts.Num());
				if (OutStaleOrInvertedInstances) OutStaleOrInvertedInstances->Reset();
				const TVertexAttributesConstRef<FVector3f> PosAttr = MD.GetVertexPositions();
				FStaticMeshConstAttributes ConstAttribs(MD);
				const TVertexInstanceAttributesConstRef<FVector3f> InstNorms = ConstAttribs.GetVertexInstanceNormals();
				const bool bMirroredTransform = (ToBodySpace.GetDeterminant() < 0.0);

				// Determine ONE consistent global winding sign per mesh (area-weighted majority vote against authored normals)
				// so stale/rotated pre-morph MetaHuman VertexInstanceNormals never invert individual triangles!
				double GlobalWindingVote = 0.0;
				if (InstNorms.IsValid())
				{
					for (const FTriangleID TID : MD.Triangles().GetElementIDs())
					{
						const TArrayView<const FVertexInstanceID> Insts = MD.GetTriangleVertexInstances(TID);
						if (Insts.Num() != 3) continue;
						const FVector P0 = ToBodySpace.TransformPosition(FVector(PosAttr[MD.GetVertexInstanceVertex(Insts[0])]));
						const FVector P1 = ToBodySpace.TransformPosition(FVector(PosAttr[MD.GetVertexInstanceVertex(Insts[1])]));
						const FVector P2 = ToBodySpace.TransformPosition(FVector(PosAttr[MD.GetVertexInstanceVertex(Insts[2])]));
						FVector AreaN = FVector::CrossProduct(P2 - P0, P1 - P0);
						if (bMirroredTransform) AreaN = -AreaN;
						if (AreaN.SquaredLength() <= 1.0e-12) continue;
						const FVector AvgAuthored = (
							NormalToBodyMat.TransformVector(FVector(InstNorms[Insts[0]])) +
							NormalToBodyMat.TransformVector(FVector(InstNorms[Insts[1]])) +
							NormalToBodyMat.TransformVector(FVector(InstNorms[Insts[2]]))).GetSafeNormal();
						if (!AvgAuthored.IsNearlyZero())
						{
							GlobalWindingVote += FVector::DotProduct(AreaN, AvgAuthored);
						}
					}
				}
				const double WindingSign = (GlobalWindingVote < 0.0) ? -1.0 : 1.0;

				for (const FTriangleID TID : MD.Triangles().GetElementIDs())
				{
					const TArrayView<const FVertexInstanceID> Insts = MD.GetTriangleVertexInstances(TID);
					if (Insts.Num() != 3) continue;
					const FVertexID V0 = MD.GetVertexInstanceVertex(Insts[0]);
					const FVertexID V1 = MD.GetVertexInstanceVertex(Insts[1]);
					const FVertexID V2 = MD.GetVertexInstanceVertex(Insts[2]);
					const FVector P0 = ToBodySpace.TransformPosition(FVector(PosAttr[V0]));
					const FVector P1 = ToBodySpace.TransformPosition(FVector(PosAttr[V1]));
					const FVector P2 = ToBodySpace.TransformPosition(FVector(PosAttr[V2]));
					// UE 5.9 front-face winding (MeshUtilities.cpp:284): (P2 - P0) x (P1 - P0); flip on negative-det mirror
					FVector AreaN = FVector::CrossProduct(P2 - P0, P1 - P0);
					if (bMirroredTransform)
					{
						AreaN = -AreaN;
					}
					AreaN *= WindingSign;
					if (AreaN.SquaredLength() <= 1.0e-12) continue;

					const int32 W0 = Info.VertToWeld.FindRef(V0);
					const int32 W1 = Info.VertToWeld.FindRef(V1);
					const int32 W2 = Info.VertToWeld.FindRef(V2);
					if (OutWeldNormSums.IsValidIndex(W0)) OutWeldNormSums[W0] += AreaN;
					if (OutWeldNormSums.IsValidIndex(W1)) OutWeldNormSums[W1] += AreaN;
					if (OutWeldNormSums.IsValidIndex(W2)) OutWeldNormSums[W2] += AreaN;
				}

				// Identify ONLY genuinely stale/inverted vertex instances (opposing triangle GeoUnitN AND strongly diverging
				// from the welded smooth geometric normal SmoothWeldN) so custom non-inverted MetaHuman DNA facial normals
				// around nostrils/eyelids/lips are preserved verbatim when bRecomputeNormals == false!
				if (InstNorms.IsValid() && OutStaleOrInvertedInstances != nullptr)
				{
					for (const FTriangleID TID : MD.Triangles().GetElementIDs())
					{
						const TArrayView<const FVertexInstanceID> Insts = MD.GetTriangleVertexInstances(TID);
						if (Insts.Num() != 3) continue;
						const FVertexID V0 = MD.GetVertexInstanceVertex(Insts[0]);
						const FVertexID V1 = MD.GetVertexInstanceVertex(Insts[1]);
						const FVertexID V2 = MD.GetVertexInstanceVertex(Insts[2]);
						const FVector P0 = ToBodySpace.TransformPosition(FVector(PosAttr[V0]));
						const FVector P1 = ToBodySpace.TransformPosition(FVector(PosAttr[V1]));
						const FVector P2 = ToBodySpace.TransformPosition(FVector(PosAttr[V2]));
						FVector AreaN = FVector::CrossProduct(P2 - P0, P1 - P0);
						if (bMirroredTransform) AreaN = -AreaN;
						AreaN *= WindingSign;
						const double AreaLenSq = AreaN.SquaredLength();
						if (AreaLenSq <= 1.0e-12) continue;
						const FVector GeoUnitN = AreaN / FMath::Sqrt(AreaLenSq);
						const FVertexID TriVerts[3] = { V0, V1, V2 };
						for (int32 c = 0; c < 3; ++c)
						{
							const FVector CornerN = NormalToBodyMat.TransformVector(FVector(InstNorms[Insts[c]])).GetSafeNormal();
							if (CornerN.IsNearlyZero() || FVector::DotProduct(GeoUnitN, CornerN) >= -0.08)
							{
								continue;
							}
							const int32 W = Info.VertToWeld.FindRef(TriVerts[c]);
							const FVector SmoothWeldN = OutWeldNormSums.IsValidIndex(W)
								? OutWeldNormSums[W].GetSafeNormal()
								: FVector::ZeroVector;
							if (SmoothWeldN.IsNearlyZero() || FVector::DotProduct(SmoothWeldN, CornerN) < 0.35)
							{
								// Only mark the specific corrupted vertex instance (do not wipe custom hard-edge / facial normals on healthy sibling instances!).
								OutStaleOrInvertedInstances->Add(Insts[c]);
							}
						}
					}
				}
			};

			auto WriteWeldNormalAndOrthonormalizeTangent = [](
				const FMeshDescription& MD,
				const TArray<FVertexID>& Verts,
				const FVector3f& NewNormalLocal,
				TVertexInstanceAttributesRef<FVector3f>& InstNormals,
				TVertexInstanceAttributesRef<FVector3f>& InstTangents) -> bool
			{
				if (!InstNormals.IsValid() || NewNormalLocal.IsNearlyZero()) return false;
				const FVector3f UnitN = NewNormalLocal.GetSafeNormal();
				if (UnitN.IsNearlyZero()) return false;
				bool bWroteAny = false;
				for (const FVertexID VID : Verts)
				{
					for (const FVertexInstanceID InstID : MD.GetVertexVertexInstanceIDs(VID))
					{
						InstNormals[InstID] = UnitN;
						bWroteAny = true;
						if (InstTangents.IsValid())
						{
							const FVector3f OldT = InstTangents[InstID];
							FVector3f OrthoT = (OldT - UnitN * FVector3f::DotProduct(OldT, UnitN)).GetSafeNormal();
							if (OrthoT.IsNearlyZero())
							{
								const FVector3f RefAxis = (FMath::Abs(UnitN.Z) < 0.9f)
									? FVector3f(0.0f, 0.0f, 1.0f)
									: FVector3f(1.0f, 0.0f, 0.0f);
								OrthoT = FVector3f::CrossProduct(RefAxis, UnitN).GetSafeNormal();
							}
							if (!OrthoT.IsNearlyZero())
							{
								InstTangents[InstID] = OrthoT;
							}
						}
					}
				}
				return bWroteAny;
			};

			const FReferenceSkeleton& BodyRefSkel = BodyMesh->GetRefSkeleton();
			const FReferenceSkeleton& FaceRefSkel = FaceMesh->GetRefSkeleton();

			// Store LOD0 unified smooth seam normals (Body space) so coarser LODs keep Body in its native
			// LOD0 smooth normal-map tangent frame without fighting baked Face LOD compensation normal maps.
			TArray<TPair<FVector, FVector>> Lod0UnifiedSeamNormals;
			auto FindNearestLod0SmoothNormal = [&](const FVector& PosBodySpace, const FVector& FallbackNormal) -> FVector
			{
				if (Lod0UnifiedSeamNormals.Num() == 0) return FallbackNormal;
				double BestD2 = DBL_MAX;
				int32 BestIdx = INDEX_NONE;
				for (int32 i = 0; i < Lod0UnifiedSeamNormals.Num(); ++i)
				{
					const double D2 = FVector::DistSquared(PosBodySpace, Lod0UnifiedSeamNormals[i].Key);
					if (D2 < BestD2)
					{
						BestD2 = D2;
						BestIdx = i;
					}
				}
				return (BestIdx != INDEX_NONE && BestD2 <= 16.0) ? Lod0UnifiedSeamNormals[BestIdx].Value : FallbackNormal;
			};

			auto DoesFaceLodUseBakedLodNormalMap = [&](const FMeshDescription& InFaceMD, int32 FaceLodIndex) -> bool
			{
				const TArray<FSkeletalMaterial>& FaceMats = FaceMesh->GetMaterials();
				const FSkeletalMeshLODInfo* LodInfo = FaceMesh->GetLODInfo(FaceLodIndex);
				const TArray<int32>* LodMaterialMap = LodInfo ? &LodInfo->LODMaterialMap : nullptr;

				auto IsNonSkinFaceSlot = [](const FName SlotName) -> bool
				{
					if (SlotName.IsNone()) return false;
					const FString SlotLower = SlotName.ToString().ToLower();
					return SlotLower.Contains(TEXT("teeth")) || SlotLower.Contains(TEXT("eye")) ||
						SlotLower.Contains(TEXT("lash")) || SlotLower.Contains(TEXT("saliva"));
				};

				auto MatIndexUsesBakedLodNormal = [&](int32 MatIdx) -> bool
				{
					if (!FaceMats.IsValidIndex(MatIdx)) return false;
					if (IsNonSkinFaceSlot(FaceMats[MatIdx].MaterialSlotName) || IsNonSkinFaceSlot(FaceMats[MatIdx].ImportedMaterialSlotName))
					{
						return false;
					}
					UMaterialInterface* Mat = FaceComponent->GetMaterial(MatIdx);
					if (!Mat) Mat = FaceMats[MatIdx].MaterialInterface;
					if (!Mat) return false;
					// Query full resolved parameter set (base material defaults + MIC/MID overrides)
					TArray<FMaterialParameterInfo> TexParams;
					TArray<FGuid> TexGuids;
					Mat->GetAllTextureParameterInfo(TexParams, TexGuids);
					for (const FMaterialParameterInfo& PInfo : TexParams)
					{
						const FString ParamLower = PInfo.Name.ToString().ToLower();
						if (ParamLower.Contains(TEXT("normal lod baked")))
						{
							UTexture* OutTex = nullptr;
							if (Mat->GetTextureParameterValue(PInfo, OutTex) && OutTex != nullptr)
							{
								return true;
							}
						}
					}
					return false;
				};

				// 1. Primary authoritative path: RenderSections via LODMaterialMap[SectionIndex] (UE 5.9 SkeletalMesh.cpp:6781-6790).
				//    LODMaterialMap is strictly indexed by built RenderSection ordinal (including chunked sections), NEVER PolygonGroup ordinal.
				if (const FSkeletalMeshRenderData* RD = FaceMesh->GetResourceForRendering())
				{
					if (RD->LODRenderData.IsValidIndex(FaceLodIndex))
					{
						const FSkeletalMeshLODRenderData& LodData = RD->LODRenderData[FaceLodIndex];
						for (int32 SectionIndex = 0; SectionIndex < LodData.RenderSections.Num(); ++SectionIndex)
						{
							const FSkelMeshRenderSection& Sec = LodData.RenderSections[SectionIndex];
							const int32 EffectiveMatIdx =
								(LodMaterialMap && LodMaterialMap->IsValidIndex(SectionIndex) && FaceMats.IsValidIndex((*LodMaterialMap)[SectionIndex]))
								? (*LodMaterialMap)[SectionIndex]
								: static_cast<int32>(Sec.MaterialIndex);
							if (MatIndexUsesBakedLodNormal(EffectiveMatIdx))
							{
								return true;
							}
						}
						return false;
					}
				}

				// 2. Fallback when compiled RenderData is absent: match PolygonGroups by MaterialSlotName / ImportedMaterialSlotName only.
				FStaticMeshConstAttributes ConstAttrs(InFaceMD);
				TPolygonGroupAttributesConstRef<FName> SlotNames = ConstAttrs.GetPolygonGroupMaterialSlotNames();
				for (const FPolygonGroupID PG : InFaceMD.PolygonGroups().GetElementIDs())
				{
					const FName SlotName = SlotNames.IsValid() ? SlotNames[PG] : NAME_None;
					if (!IsNonSkinFaceSlot(SlotName))
					{
						for (int32 mIdx = 0; mIdx < FaceMats.Num(); ++mIdx)
						{
							if (FaceMats[mIdx].MaterialSlotName == SlotName || FaceMats[mIdx].ImportedMaterialSlotName == SlotName)
							{
								if (MatIndexUsesBakedLodNormal(mIdx))
								{
									return true;
								}
							}
						}
					}
				}
				return false;
			};

			for (int32 BodyLodIdx : SortedBodyLods)
			{
				const TArray<int32>* MappedFaceLods = BodyLodToFaceLods.Find(BodyLodIdx);
				if (!MappedFaceLods || MappedFaceLods->IsEmpty()) continue;
				const int32 FaceLodIdx = (*MappedFaceLods)[0];
				if (!BodyMesh->HasMeshDescription(BodyLodIdx) || !FaceMesh->HasMeshDescription(FaceLodIdx))
				{
					continue;
				}
				FMeshDescription* BodyMD = BodyMesh->GetMeshDescription(BodyLodIdx);
				FMeshDescription* FaceMD = FaceMesh->GetMeshDescription(FaceLodIdx);
				if (!BodyMD || !FaceMD) continue;

				FMeshBoundaryInfo BodyInfo, FaceInfo;
				ExtractBoundaryInfo(*BodyMD, FTransform::Identity, BodyInfo);
				ExtractBoundaryInfo(*FaceMD, FaceToBody, FaceInfo);

				if (BodyInfo.BoundaryWeldIds.Num() == 0 || FaceInfo.BoundaryWeldIds.Num() == 0)
				{
					continue;
				}

				// Pair each Body boundary weld cluster to its nearest Face boundary weld cluster (within MaxSearchCm)
				TArray<int32> FaceBoundList = FaceInfo.BoundaryWeldIds.Array();
				TMap<int32, int32> BodyWeldToFaceWeld;
				TMap<int32, int32> FaceWeldToBodyWeld;

				for (int32 BW : BodyInfo.BoundaryWeldIds)
				{
					const FVector& PB = BodyInfo.WeldPosBodySpace[BW];
					double BestD2 = MaxSearchSq;
					int32 BestFW = INDEX_NONE;
					for (int32 FW : FaceBoundList)
					{
						const double D2 = FVector::DistSquared(PB, FaceInfo.WeldPosBodySpace[FW]);
						if (D2 <= BestD2)
						{
							BestD2 = D2;
							BestFW = FW;
						}
					}
					if (BestFW != INDEX_NONE)
					{
						BodyWeldToFaceWeld.Add(BW, BestFW);
						if (!FaceWeldToBodyWeld.Contains(BestFW))
						{
							FaceWeldToBodyWeld.Add(BestFW, BW);
						}
						else
						{
							const int32 PrevBW = FaceWeldToBodyWeld[BestFW];
							if (BestD2 < FVector::DistSquared(BodyInfo.WeldPosBodySpace[PrevBW], FaceInfo.WeldPosBodySpace[BestFW]))
							{
								FaceWeldToBodyWeld[BestFW] = BW;
							}
						}
					}
				}

				if (BodyWeldToFaceWeld.Num() == 0)
				{
					continue;
				}

				bool bCalledBodyModifyThisLod = false;
				auto EnsureBodyModifyThisLod = [&]()
				{
					if (!bCalledBodyModifyThisLod)
					{
						BodyMesh->Modify();
						BodyMesh->ModifyMeshDescription(BodyLodIdx);
						bCalledBodyModifyThisLod = true;
					}
				};
				bool bCalledFaceModifyThisLod = false;
				auto EnsureFaceModifyThisLod = [&]()
				{
					if (!bCalledFaceModifyThisLod)
					{
						FaceMesh->Modify();
						FaceMesh->ModifyMeshDescription(FaceLodIdx);
						bCalledFaceModifyThisLod = true;
					}
				};

				const bool bFaceUsesBakedLodNormalComp = (FaceLodIdx > 0) && DoesFaceLodUseBakedLodNormalMap(*FaceMD, FaceLodIdx);
				const bool bWillModifyFaceThisLod = bWeldGeometryAndNormalsAcrossLods && !bFaceUsesBakedLodNormalComp && bCanMutateFaceMesh;
				bool bMutatedBodyGeomOrNormalsThisLod = false;
				bool bMutatedFaceThisLod = false;
				int32 CopiedWeightsThisLod = 0;

				TVertexAttributesRef<FVector3f> BodyPosAttr = BodyMD->GetVertexPositions();
				FStaticMeshAttributes BodyAttribs(*BodyMD);
				FStaticMeshAttributes FaceAttribs(*FaceMD);
				TVertexInstanceAttributesRef<FVector3f> BodyInstNormals = BodyAttribs.GetVertexInstanceNormals();
				TVertexInstanceAttributesRef<FVector3f> BodyInstTangents = BodyAttribs.GetVertexInstanceTangents();
				TVertexInstanceAttributesRef<FVector3f> FaceInstNormals = FaceAttribs.GetVertexInstanceNormals();
				TVertexInstanceAttributesRef<FVector3f> FaceInstTangents = FaceAttribs.GetVertexInstanceTangents();

				TArray<TPair<FVector, FVector>> CurrentLodSeamNormals;
				if (bWeldGeometryAndNormalsAcrossLods)
				{
					// Step 2B: Exact 0.000 mm Position Weld on primary Body<->Face 1:1 pairs (prevents many-to-one collar edge collapse)
					struct FMovedSeamAnchor
					{
						FVector OrigPos;
						FVector Delta;
					};
					TArray<FMovedSeamAnchor> MovedAnchors;
					TSet<int32> SeamBodyWelds;
					TSet<int32> SnappedPrimaryBodyWelds;
					for (const auto& Pair : BodyWeldToFaceWeld)
					{
						const int32 BW = Pair.Key;
						const int32 FW = Pair.Value;
						SeamBodyWelds.Add(BW);
						// Only snap positions for the closest primary Body weld per Face weld to avoid collapsing distinct collar edges onto one point;
						// non-primary boundary welds stay out of SnappedPrimaryBodyWelds so they receive smooth feathering instead of remaining frozen spikes.
						const bool bIsPrimaryForFaceWeld = (FaceWeldToBodyWeld.FindRef(FW) == BW);
						if (!bIsPrimaryForFaceWeld) continue;
						SnappedPrimaryBodyWelds.Add(BW);

						const FVector OrigP = BodyInfo.WeldPosBodySpace[BW];
						const FVector TargetP = FaceInfo.WeldPosBodySpace[FW];
						const FVector Delta = TargetP - OrigP;
						const float GapMm = static_cast<float>(Delta.Size() * 10.0);
						Report.MaxClosedPositionGapMm = FMath::Max(Report.MaxClosedPositionGapMm, GapMm);

						if (GapMm > 0.005f)
						{
							EnsureBodyModifyThisLod();
							MovedAnchors.Add({ OrigP, Delta });
							for (const FVertexID VID : BodyInfo.WeldToVerts[BW])
							{
								BodyPosAttr[VID] = FVector3f(TargetP);
							}
							BodyInfo.WeldPosBodySpace[BW] = TargetP;
							bMutatedBodyGeomOrNormalsThisLod = true;
						}
						Report.TotalWeldedBoundaryVertices += BodyInfo.WeldToVerts[BW].Num();
					}

					// Smoothly feather interior (and non-primary boundary) Body vertices within FeatherRadCm of moved seam anchors
					TSet<int32> FeatheredBodyWelds;
					if (MovedAnchors.Num() > 0 && FeatherRadCm > 0.05)
					{
						FBox AnchorBox(ForceInit);
						for (const FMovedSeamAnchor& A : MovedAnchors) AnchorBox += A.OrigPos;
						AnchorBox = AnchorBox.ExpandBy(FeatherRadCm);

						for (int32 W = 0; W < BodyInfo.WeldToVerts.Num(); ++W)
						{
							if (SnappedPrimaryBodyWelds.Contains(W)) continue;
							const FVector& PW = BodyInfo.WeldPosBodySpace[W];
							if (!AnchorBox.IsInsideOrOn(PW)) continue;

							double WeightSum = 0.0;
							FVector BlendedDelta = FVector::ZeroVector;
							double MinDist = FeatherRadCm;
							for (const FMovedSeamAnchor& A : MovedAnchors)
							{
								const double D2 = FVector::DistSquared(PW, A.OrigPos);
								if (D2 >= FeatherRadSq) continue;
								const double D = FMath::Sqrt(D2);
								MinDist = FMath::Min(MinDist, D);
								const double InvW = 1.0 / (D2 + 0.04);
								WeightSum += InvW;
								BlendedDelta += A.Delta * InvW;
							}
							if (WeightSum > 0.0 && MinDist < FeatherRadCm)
							{
								EnsureBodyModifyThisLod();
								const double T = FMath::Clamp(1.0 - (MinDist / FeatherRadCm), 0.0, 1.0);
								const double SmoothW = T * T * (3.0 - 2.0 * T);
								const FVector NewP = PW + (BlendedDelta / WeightSum) * SmoothW;
								for (const FVertexID VID : BodyInfo.WeldToVerts[W])
								{
									BodyPosAttr[VID] = FVector3f(NewP);
								}
								BodyInfo.WeldPosBodySpace[W] = NewP;
								FeatheredBodyWelds.Add(W);
								Report.TotalFeatheredInteriorVertices += BodyInfo.WeldToVerts[W].Num();
								bMutatedBodyGeomOrNormalsThisLod = true;
							}
						}
					}

					// Step 2C: Cross-Mesh Shared Area-Weighted Smooth Boundary Normals across union of Body + Face incident triangles
					TArray<FVector> BodyAreaNorms, FaceAreaNorms;
					TSet<FVertexInstanceID> BodyStaleInstances, FaceStaleInstances;
					AccumulateAreaWeightedNormals(*BodyMD, BodyInfo, FTransform::Identity, FMatrix::Identity, BodyAreaNorms, &BodyStaleInstances);
					AccumulateAreaWeightedNormals(*FaceMD, FaceInfo, FaceToBody, FaceToBodyNormalMat, FaceAreaNorms, &FaceStaleInstances);

					// UE 5.9 MeshUtilities.cpp:3810 recomputes normals per-corner wherever WedgeTangentZ.IsNearlyZero():
					// - When bWasRecomputeNormals == true, zero all instances so flipping bRecomputeNormals = false keeps interior smooth.
					// - When bWasRecomputeNormals == false, zero ONLY genuinely stale/inverted pre-morph instances so custom DNA/Maya
					//   facial/body normals are preserved untouched!
					auto ClearInteriorNormalsForBuild = [](
						const FMeshDescription& MD,
						TVertexInstanceAttributesRef<FVector3f>& NormAttr,
						bool bZeroAllForRecomputeTransition,
						const TSet<FVertexInstanceID>& StaleInstances)
					{
						if (!NormAttr.IsValid()) return;
						if (bZeroAllForRecomputeTransition)
						{
							for (const FVertexInstanceID InstID : MD.VertexInstances().GetElementIDs())
							{
								NormAttr[InstID] = FVector3f::ZeroVector;
							}
						}
						else
						{
							for (const FVertexInstanceID InstID : StaleInstances)
							{
								if (MD.IsVertexInstanceValid(InstID))
								{
									NormAttr[InstID] = FVector3f::ZeroVector;
								}
							}
						}
					};
					const bool bBodyWasRecomputeNormals = (BodyMesh->GetLODInfo(BodyLodIdx) != nullptr && BodyMesh->GetLODInfo(BodyLodIdx)->BuildSettings.bRecomputeNormals);
					const bool bFaceWasRecomputeNormals = (FaceMesh->GetLODInfo(FaceLodIdx) != nullptr && FaceMesh->GetLODInfo(FaceLodIdx)->BuildSettings.bRecomputeNormals);
					const bool bBodyNeedsInteriorNormalRefresh = bBodyWasRecomputeNormals || (BodyStaleInstances.Num() > 0);
					const bool bFaceNeedsInteriorNormalRefresh = bFaceWasRecomputeNormals || (FaceStaleInstances.Num() > 0);
					bool bClearedBodyInteriorNormals = false;
					bool bClearedFaceInteriorNormals = false;

					// Sum all incident Body area normals mapped to each Face weld so many-to-one welds average cleanly
					TMap<int32, FVector> FaceWeldBodyNormSums;
					for (const auto& Pair : BodyWeldToFaceWeld)
					{
						FaceWeldBodyNormSums.FindOrAdd(Pair.Value) += BodyAreaNorms[Pair.Key];
					}

					// When FaceMesh is read-only (and doesn't use a baked LOD normal map), match Body directly to Face's
					// existing authored VertexInstanceNormals (falling back to FaceAreaNorms) so Body closes 100% of
					// the normal split instead of stopping halfway at a 50/50 blend.
					auto ComputeFaceAuthoredNormalInBodySpace = [&](int32 FW) -> FVector
					{
						// Only trust FaceMD's VertexInstanceNormals when Face builds with bRecomputeNormals == false;
						// when bRecomputeNormals == true UE ignores stored FaceInstNormals and renders FaceAreaNorms.
						if (!bFaceWasRecomputeNormals && FaceInstNormals.IsValid() && FaceInfo.WeldToVerts.IsValidIndex(FW))
						{
							FVector Sum = FVector::ZeroVector;
							for (const FVertexID FVID : FaceInfo.WeldToVerts[FW])
							{
								for (const FVertexInstanceID FInstID : FaceMD->GetVertexVertexInstanceIDs(FVID))
								{
									const FVector N = FaceToBodyNormalMat.TransformVector(FVector(FaceInstNormals[FInstID])).GetSafeNormal();
									if (!N.IsNearlyZero())
									{
										Sum += N;
									}
								}
							}
							if (!Sum.IsNearlyZero())
							{
								return Sum.GetSafeNormal();
							}
						}
						return FaceAreaNorms.IsValidIndex(FW) ? FaceAreaNorms[FW].GetSafeNormal() : FVector::ZeroVector;
					};
					const bool bMatchReadOnlyFaceExactly = (!bWillModifyFaceThisLod && !bFaceUsesBakedLodNormalComp);

					for (const auto& Pair : BodyWeldToFaceWeld)
					{
						const int32 BW = Pair.Key;
						const int32 FW = Pair.Value;
						const FVector NB = BodyAreaNorms[BW].GetSafeNormal();
						const FVector NF = FaceAreaNorms[FW].GetSafeNormal();
						if (!NB.IsNearlyZero() && !NF.IsNearlyZero())
						{
							const float PreAng = static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(NB, NF), -1.0, 1.0))));
							Report.MaxPreWeldNormalDivergenceDeg = FMath::Max(Report.MaxPreWeldNormalDivergenceDeg, PreAng);
						}

						const FVector CombinedLocal = (FaceWeldBodyNormSums.FindRef(FW) + FaceAreaNorms[FW]).GetSafeNormal();
						FVector LocalTarget = CombinedLocal;
						if (bMatchReadOnlyFaceExactly)
						{
							const FVector ReadOnlyFaceN = ComputeFaceAuthoredNormalInBodySpace(FW);
							if (!ReadOnlyFaceN.IsNearlyZero())
							{
								LocalTarget = ReadOnlyFaceN;
							}
						}
						const FVector TargetBodyNormal = (BodyLodIdx == 0)
							? LocalTarget
							: FindNearestLod0SmoothNormal(BodyInfo.WeldPosBodySpace[BW], LocalTarget);

						if (BodyLodIdx == 0 && !TargetBodyNormal.IsNearlyZero())
						{
							Lod0UnifiedSeamNormals.Emplace(BodyInfo.WeldPosBodySpace[BW], TargetBodyNormal);
						}

						if (!TargetBodyNormal.IsNearlyZero())
						{
							CurrentLodSeamNormals.Emplace(BodyInfo.WeldPosBodySpace[BW], TargetBodyNormal);
							EnsureBodyModifyThisLod();
							if (bBodyNeedsInteriorNormalRefresh && !bClearedBodyInteriorNormals)
							{
								ClearInteriorNormalsForBuild(*BodyMD, BodyInstNormals, bBodyWasRecomputeNormals, BodyStaleInstances);
								bClearedBodyInteriorNormals = true;
							}
							if (WriteWeldNormalAndOrthonormalizeTangent(*BodyMD, BodyInfo.WeldToVerts[BW], FVector3f(TargetBodyNormal), BodyInstNormals, BodyInstTangents))
							{
								bMutatedBodyGeomOrNormalsThisLod = true;
							}
						}
					}

					if (bWillModifyFaceThisLod)
					{
						for (const auto& FKV : FaceWeldBodyNormSums)
						{
							const int32 FW = FKV.Key;
							const FVector CombinedLocal = (FKV.Value + FaceAreaNorms[FW]).GetSafeNormal();
							const FVector TargetBodyNormal = (BodyLodIdx == 0)
								? CombinedLocal
								: FindNearestLod0SmoothNormal(FaceInfo.WeldPosBodySpace[FW], CombinedLocal);
							if (!TargetBodyNormal.IsNearlyZero())
							{
								const FVector SharedFaceSpace = BodyToFaceNormalMat.TransformVector(TargetBodyNormal).GetSafeNormal();
								if (bFaceNeedsInteriorNormalRefresh && !bClearedFaceInteriorNormals && !SharedFaceSpace.IsNearlyZero())
								{
									EnsureFaceModifyThisLod();
									ClearInteriorNormalsForBuild(*FaceMD, FaceInstNormals, bFaceWasRecomputeNormals, FaceStaleInstances);
									bClearedFaceInteriorNormals = true;
								}
								EnsureFaceModifyThisLod();
								if (WriteWeldNormalAndOrthonormalizeTangent(*FaceMD, FaceInfo.WeldToVerts[FW], FVector3f(SharedFaceSpace), FaceInstNormals, FaceInstTangents))
								{
									bMutatedFaceThisLod = true;
								}
							}
						}
					}

					// Cover any remaining Face seam welds not targeted by Body->Face (handles unequal LOD ring density)
					if (bWillModifyFaceThisLod)
					{
						for (int32 FW : FaceInfo.BoundaryWeldIds)
						{
							if (FaceWeldToBodyWeld.Contains(FW)) continue;
							const FVector& PF = FaceInfo.WeldPosBodySpace[FW];
							double BestD2 = MaxSearchSq;
							int32 BestBW = INDEX_NONE;
							for (int32 BW : SeamBodyWelds)
							{
								const double D2 = FVector::DistSquared(PF, BodyInfo.WeldPosBodySpace[BW]);
								if (D2 <= BestD2) { BestD2 = D2; BestBW = BW; }
							}
							if (BestBW != INDEX_NONE)
							{
								const FVector CombinedLocal = (BodyAreaNorms[BestBW] + FaceAreaNorms[FW]).GetSafeNormal();
								const FVector TargetNormal = (BodyLodIdx == 0)
									? CombinedLocal
									: FindNearestLod0SmoothNormal(PF, CombinedLocal);
								if (!TargetNormal.IsNearlyZero())
								{
									const FVector SharedFaceSpace = BodyToFaceNormalMat.TransformVector(TargetNormal).GetSafeNormal();
									if (bFaceNeedsInteriorNormalRefresh && !bClearedFaceInteriorNormals && !SharedFaceSpace.IsNearlyZero())
									{
										EnsureFaceModifyThisLod();
										ClearInteriorNormalsForBuild(*FaceMD, FaceInstNormals, bFaceWasRecomputeNormals, FaceStaleInstances);
										bClearedFaceInteriorNormals = true;
									}
									EnsureFaceModifyThisLod();
									if (WriteWeldNormalAndOrthonormalizeTangent(*FaceMD, FaceInfo.WeldToVerts[FW], FVector3f(SharedFaceSpace), FaceInstNormals, FaceInstTangents))
									{
										bMutatedFaceThisLod = true;
									}
								}
							}
						}
					}

					// Refresh smooth normals on feathered interior Body vertices (skip SeamBodyWelds so non-primary seam welds keep cross-mesh normals!)
					for (int32 FW : FeatheredBodyWelds)
					{
						if (SeamBodyWelds.Contains(FW)) continue;
						const FVector SmoothN = BodyAreaNorms[FW].GetSafeNormal();
						if (!SmoothN.IsNearlyZero())
						{
							EnsureBodyModifyThisLod();
							if (WriteWeldNormalAndOrthonormalizeTangent(*BodyMD, BodyInfo.WeldToVerts[FW], FVector3f(SmoothN), BodyInstNormals, BodyInstTangents))
							{
								bMutatedBodyGeomOrNormalsThisLod = true;
							}
						}
					}
				}

				// Step 2D: Cross-Mesh Seam Skin-Weight Parity (copy paired Face bone weights onto Body seam vertices)
				// Walks Face-only bones (e.g. FACIAL_* platysma/neck joints) or Body BonesToRemove joints up FaceRefSkel
				// to the nearest surviving shared Body ancestor so seam vertices are never abandoned or re-stripped on Build()!
				if (bCopySeamSkinWeights)
				{
					TSet<FName> BodyRemovedThisLod;
					if (const FSkeletalMeshLODInfo* BodyLodInfo = BodyMesh->GetLODInfo(BodyLodIdx))
					{
						for (const FBoneReference& BR : BodyLodInfo->BonesToRemove)
						{
							if (!BR.BoneName.IsNone()) BodyRemovedThisLod.Add(BR.BoneName);
						}
					}
					TSet<FName> FaceRemovedThisLod;
					if (const FSkeletalMeshLODInfo* FaceLodInfo = FaceMesh->GetLODInfo(FaceLodIdx))
					{
						for (const FBoneReference& BR : FaceLodInfo->BonesToRemove)
						{
							if (!BR.BoneName.IsNone()) FaceRemovedThisLod.Add(BR.BoneName);
						}
					}
					auto IsBodyBoneRemovedThisLod = [&](int32 BodyBoneIdx) -> bool
					{
						if (BodyRemovedThisLod.IsEmpty()) return false;
						int32 Cur = BodyBoneIdx;
						int32 Guard = 0;
						while (Cur != INDEX_NONE && Guard++ < 256)
						{
							if (BodyRemovedThisLod.Contains(BodyRefSkel.GetBoneName(Cur))) return true;
							const int32 Parent = BodyRefSkel.GetParentIndex(Cur);
							if (Parent == Cur) break;
							Cur = Parent;
						}
						return false;
					};
					auto IsFaceBoneRemovedThisLod = [&](int32 FaceBoneIdx) -> bool
					{
						if (FaceRemovedThisLod.IsEmpty()) return false;
						int32 Cur = FaceBoneIdx;
						int32 Guard = 0;
						while (Cur != INDEX_NONE && Guard++ < 256)
						{
							if (FaceRemovedThisLod.Contains(FaceRefSkel.GetBoneName(Cur))) return true;
							const int32 Parent = FaceRefSkel.GetParentIndex(Cur);
							if (Parent == Cur) break;
							Cur = Parent;
						}
						return false;
					};

					FSkeletalMeshAttributes BodySkelAttrs(*BodyMD);
					FSkeletalMeshAttributes FaceSkelAttrs(*FaceMD);
					FSkinWeightsVertexAttributesRef BodyVSW = BodySkelAttrs.GetVertexSkinWeights();
					FSkinWeightsVertexAttributesRef FaceVSW = FaceSkelAttrs.GetVertexSkinWeights();
					if (BodyVSW.IsValid() && FaceVSW.IsValid())
					{
						for (const auto& Pair : BodyWeldToFaceWeld)
						{
							const int32 BW = Pair.Key;
							const int32 FW = Pair.Value;
							if (FaceInfo.WeldToVerts[FW].Num() == 0) continue;
							const FVertexID FaceSampleVID = FaceInfo.WeldToVerts[FW][0];

							TMap<int32, float> DestWeightAccum;
							float TotalMappedWeight = 0.0f;
							bool bAllBonesMapped = true;
							for (UE::AnimationCore::FBoneWeight SrcW : FaceVSW.Get(FaceSampleVID))
							{
								if (SrcW.GetWeight() <= 0.0f) continue;
								int32 CurFaceBone = SrcW.GetBoneIndex();
								int32 DstBoneIdx = INDEX_NONE;
								int32 WalkGuard = 0;
								while (FaceRefSkel.IsValidIndex(CurFaceBone) && WalkGuard++ < 256)
								{
									if (!IsFaceBoneRemovedThisLod(CurFaceBone))
									{
										const int32 CandBodyIdx = BodyRefSkel.FindBoneIndex(FaceRefSkel.GetBoneName(CurFaceBone));
										if (CandBodyIdx != INDEX_NONE && !IsBodyBoneRemovedThisLod(CandBodyIdx))
										{
											DstBoneIdx = CandBodyIdx;
											break;
										}
									}
									const int32 ParentFaceBone = FaceRefSkel.GetParentIndex(CurFaceBone);
									if (ParentFaceBone == CurFaceBone) break;
									CurFaceBone = ParentFaceBone;
								}
								if (DstBoneIdx == INDEX_NONE) { bAllBonesMapped = false; break; }
								DestWeightAccum.FindOrAdd(DstBoneIdx) += SrcW.GetWeight();
								TotalMappedWeight += SrcW.GetWeight();
							}

							if (bAllBonesMapped && DestWeightAccum.Num() > 0 && TotalMappedWeight > 1.0e-5f)
							{
								TArray<UE::AnimationCore::FBoneWeight> MappedWeights;
								MappedWeights.Reserve(DestWeightAccum.Num());
								for (const TPair<int32, float>& KV : DestWeightAccum)
								{
									MappedWeights.Emplace(static_cast<FBoneIndexType>(KV.Key), KV.Value / TotalMappedWeight);
								}
								EnsureBodyModifyThisLod();
								const UE::AnimationCore::FBoneWeights NewWeights = UE::AnimationCore::FBoneWeights::Create(MappedWeights);
								for (const FVertexID BodyVID : BodyInfo.WeldToVerts[BW])
								{
									BodyVSW.Set(BodyVID, NewWeights);
									++CopiedWeightsThisLod;
									++Report.TotalCopiedSkinWeightVertices;
								}
							}
						}
					}
				}

				// Preserve existing external/procedural UMorphTargets, skin weight profiles, vertex attributes, and vertex colors!
				// UE 5.9 USkeletalMesh::CommitMeshDescription defaults all 4 flags to true, which strips UMorphTargets not stored in FMeshDescription.
				USkeletalMesh::FCommitMeshDescriptionParams PreserveMetadataCommitParams;
				PreserveMetadataCommitParams.bUpdateMorphTargets = false;
				PreserveMetadataCommitParams.bUpdateSkinWeightProfiles = false;
				PreserveMetadataCommitParams.bUpdateVertexAttributes = false;
				PreserveMetadataCommitParams.bUpdateVertexColors = false;

				// Lock bRecomputeNormals = false ONLY on meshes whose normals we authored (preserving bRecomputeTangents for MikkTSpace!),
				// and commit/dirty BodyMesh ONLY when geometry, normals, or skin weights actually mutated BodyMD.
				if (bMutatedBodyGeomOrNormalsThisLod || CopiedWeightsThisLod > 0)
				{
					if (bMutatedBodyGeomOrNormalsThisLod)
					{
						if (FSkeletalMeshLODInfo* BodyLodInfo = BodyMesh->GetLODInfo(BodyLodIdx))
						{
							EnsureBodyModifyThisLod();
							BodyLodInfo->BuildSettings.bRecomputeNormals = false;
						}
					}
					SeamDiffInternal::NeutralizeLodAutoReductionIfActive(BodyMesh, BodyLodIdx);
					BodyMesh->CommitMeshDescription(BodyLodIdx, PreserveMetadataCommitParams);
					bModifiedBody = true;
				}

				if (bWillModifyFaceThisLod && bMutatedFaceThisLod)
				{
					if (FSkeletalMeshLODInfo* FaceLodInfo = FaceMesh->GetLODInfo(FaceLodIdx))
					{
						EnsureFaceModifyThisLod();
						FaceLodInfo->BuildSettings.bRecomputeNormals = false;
					}
					SeamDiffInternal::NeutralizeLodAutoReductionIfActive(FaceMesh, FaceLodIdx);
					FaceMesh->CommitMeshDescription(FaceLodIdx, PreserveMetadataCommitParams);
					bModifiedFace = true;
				}
				if (bMutatedBodyGeomOrNormalsThisLod || bMutatedFaceThisLod)
				{
					++Report.WeldedLodCount;
				}

				// Also align any additional Face LODs mapped to this BodyLodIdx (covers both MetaHuman 8-LOD odd pairs
				// AND ULODSyncComponent::CustomLODMapping clamps such as Body LOD 1 <-> Face LODs 2..7!)
				if (bWeldGeometryAndNormalsAcrossLods && bCanMutateFaceMesh && CurrentLodSeamNormals.Num() > 0 && MappedFaceLods->Num() > 1)
				{
					for (int32 ExtraIdx = 1; ExtraIdx < MappedFaceLods->Num(); ++ExtraIdx)
					{
						const int32 ExtraFaceLodIdx = (*MappedFaceLods)[ExtraIdx];
						if (!FaceMesh->HasMeshDescription(ExtraFaceLodIdx)) continue;
						if (FMeshDescription* ExtraFaceMD = FaceMesh->GetMeshDescription(ExtraFaceLodIdx))
						{
							const bool bExtraUsesBakedComp = DoesFaceLodUseBakedLodNormalMap(*ExtraFaceMD, ExtraFaceLodIdx);
							if (!bExtraUsesBakedComp)
							{
								bool bCalledExtraModify = false;
								bool bMutatedExtraFace = false;
								const bool bExtraWasRecomputeNormals = (FaceMesh->GetLODInfo(ExtraFaceLodIdx) != nullptr &&
									FaceMesh->GetLODInfo(ExtraFaceLodIdx)->BuildSettings.bRecomputeNormals);
								bool bClearedExtraNormals = false;
								FMeshBoundaryInfo ExtraFaceInfo;
								ExtractBoundaryInfo(*ExtraFaceMD, FaceToBody, ExtraFaceInfo);
								FStaticMeshAttributes ExtraFaceAttribs(*ExtraFaceMD);
								TVertexInstanceAttributesRef<FVector3f> ExtraNorms = ExtraFaceAttribs.GetVertexInstanceNormals();
								TVertexInstanceAttributesRef<FVector3f> ExtraTans = ExtraFaceAttribs.GetVertexInstanceTangents();
								for (int32 FW : ExtraFaceInfo.BoundaryWeldIds)
								{
									const FVector& PF = ExtraFaceInfo.WeldPosBodySpace[FW];
									double BestD2 = MaxSearchSq;
									int32 BestIdx = INDEX_NONE;
									for (int32 i = 0; i < CurrentLodSeamNormals.Num(); ++i)
									{
										const double D2 = FVector::DistSquared(PF, CurrentLodSeamNormals[i].Key);
										if (D2 <= BestD2) { BestD2 = D2; BestIdx = i; }
									}
									if (BestIdx != INDEX_NONE)
									{
										const FVector SharedFaceSpace = BodyToFaceNormalMat.TransformVector(CurrentLodSeamNormals[BestIdx].Value).GetSafeNormal();
										if (!SharedFaceSpace.IsNearlyZero())
										{
											if (!bCalledExtraModify)
											{
												FaceMesh->Modify();
												FaceMesh->ModifyMeshDescription(ExtraFaceLodIdx);
												bCalledExtraModify = true;
											}
											if (bExtraWasRecomputeNormals && !bClearedExtraNormals && ExtraNorms.IsValid())
											{
												for (const FVertexInstanceID InstID : ExtraFaceMD->VertexInstances().GetElementIDs())
												{
													ExtraNorms[InstID] = FVector3f::ZeroVector;
												}
												bClearedExtraNormals = true;
											}
											if (WriteWeldNormalAndOrthonormalizeTangent(*ExtraFaceMD, ExtraFaceInfo.WeldToVerts[FW], FVector3f(SharedFaceSpace), ExtraNorms, ExtraTans))
											{
												bMutatedExtraFace = true;
											}
										}
									}
								}
								if (bMutatedExtraFace)
								{
									if (FSkeletalMeshLODInfo* ExtraFaceLodInfo = FaceMesh->GetLODInfo(ExtraFaceLodIdx))
									{
										ExtraFaceLodInfo->BuildSettings.bRecomputeNormals = false;
									}
									SeamDiffInternal::NeutralizeLodAutoReductionIfActive(FaceMesh, ExtraFaceLodIdx);
									FaceMesh->CommitMeshDescription(ExtraFaceLodIdx, PreserveMetadataCommitParams);
									bModifiedFace = true;
								}
							}
						}
					}
				}
			}

			TArray<SeamDiffInternal::FExternalMorphTargetBackup> BodyMorphBackups;
			TArray<SeamDiffInternal::FExternalMorphTargetBackup> FaceMorphBackups;
			TArray<USkinnedAsset*> ModifiedSkinnedAssets;
			if (bModifiedBody)
			{
				SeamDiffInternal::SnapshotExternalMorphTargets(BodyMesh, BodyMorphBackups);
				BodyMesh->PostEditChange();
				BodyMesh->MarkPackageDirty();
				ModifiedSkinnedAssets.Add(BodyMesh);
			}
			if (bModifiedFace)
			{
				SeamDiffInternal::SnapshotExternalMorphTargets(FaceMesh, FaceMorphBackups);
				FaceMesh->PostEditChange();
				FaceMesh->MarkPackageDirty();
				ModifiedSkinnedAssets.Add(FaceMesh);
			}

			if (ModifiedSkinnedAssets.Num() > 0)
			{
				// Wait for UE 5.9 async SkeletalMesh compilation to finish before recreating component render
				// states; otherwise CreateRenderState_Concurrent re-enters via ~FSkinnedMeshComponentRecreateRenderStateContext
				// and trips check(!bRenderStateCreated) on GPU RHI (or races worker threads under -NullRHI).
				FSkinnedAssetCompilingManager::Get().FinishCompilation(ModifiedSkinnedAssets);
				if (bModifiedBody)
				{
					SeamDiffInternal::RestoreMissingExternalMorphTargets(BodyMesh, BodyMorphBackups);
				}
				if (bModifiedFace)
				{
					SeamDiffInternal::RestoreMissingExternalMorphTargets(FaceMesh, FaceMorphBackups);
				}

				BodyComponent->MarkRenderStateDirty();
				FaceComponent->MarkRenderStateDirty();
				if (BodyComponent->IsRegistered()) BodyComponent->RecreateRenderState_Concurrent();
				if (FaceComponent->IsRegistered()) FaceComponent->RecreateRenderState_Concurrent();
				BodyComponent->RefreshBoneTransforms();
				FaceComponent->RefreshBoneTransforms();
				FlushRenderingCommands();

				// Detect & synchronously rebuild any attached UGroomComponent UGroomBindingAsset referencing the rebuilt
				// BodyMesh or FaceMesh via zero-link UE reflection (prevents 100-pt RBF grooms turning invisible after seam weld!).
				TArray<UActorComponent*> CandidateGroomComps;
				auto CollectAttachedGroomComps = [&CandidateGroomComps](USceneComponent* RootComp)
				{
					if (!RootComp) return;
					TArray<USceneComponent*> Children;
					RootComp->GetChildrenComponents(/*bIncludeAllDescendants=*/true, Children);
					for (USceneComponent* Child : Children)
					{
						if (Child && Child->GetClass() && Child->GetClass()->GetName().Contains(TEXT("GroomComponent")))
						{
							CandidateGroomComps.AddUnique(Child);
						}
					}
				};
				auto CollectActorAndAttachedHierarchyGrooms = [&CandidateGroomComps](AActor* RootActor)
				{
					if (!IsValid(RootActor)) return;
					TArray<AActor*> ActorsToScan;
					ActorsToScan.Add(RootActor);
					TArray<AActor*> AttachedActors;
					RootActor->GetAttachedActors(AttachedActors, /*bResetArray=*/true, /*bRecursivelyIncludeAttachedActors=*/true);
					for (AActor* Att : AttachedActors)
					{
						if (IsValid(Att)) ActorsToScan.AddUnique(Att);
					}
					for (AActor* Act : ActorsToScan)
					{
						TInlineComponentArray<UActorComponent*> ActComps(Act);
						for (UActorComponent* AC : ActComps)
						{
							if (AC && AC->GetClass() && AC->GetClass()->GetName().Contains(TEXT("GroomComponent")))
							{
								CandidateGroomComps.AddUnique(AC);
							}
						}
					}
				};
				CollectAttachedGroomComps(BodyComponent);
				CollectAttachedGroomComps(FaceComponent);
				CollectActorAndAttachedHierarchyGrooms(FaceComponent->GetOwner());
				if (BodyComponent->GetOwner() != FaceComponent->GetOwner())
				{
					CollectActorAndAttachedHierarchyGrooms(BodyComponent->GetOwner());
				}

				FGroomBackendHooks GroomHooks;
				const bool bHasGroomHooks = TryGetGroomBackend(GroomHooks);
				TSet<UObject*> ProcessedBindings;
				TSet<UObject*> RebuiltBindings;
				for (UActorComponent* GroomCompObj : CandidateGroomComps)
				{
					if (!IsValid(GroomCompObj)) continue;
					UObject* BindingObj = nullptr;
					if (const FObjectPropertyBase* BindProp = FindFProperty<FObjectPropertyBase>(GroomCompObj->GetClass(), TEXT("BindingAsset")))
					{
						BindingObj = BindProp->GetObjectPropertyValue_InContainer(GroomCompObj);
					}
					if (!BindingObj)
					{
						if (const FObjectPropertyBase* PendingProp = FindFProperty<FObjectPropertyBase>(GroomCompObj->GetClass(), TEXT("BindingAssetBeingLoaded")))
						{
							BindingObj = PendingProp->GetObjectPropertyValue_InContainer(GroomCompObj);
						}
					}
					if (!IsValid(BindingObj) || ProcessedBindings.Contains(BindingObj)) continue;

					UObject* TargetMeshObj = nullptr;
					if (UFunction* GetTgtFn = BindingObj->GetClass()->FindFunctionByName(TEXT("GetTargetSkeletalMesh")))
					{
						if (const FObjectPropertyBase* RetP = CastField<FObjectPropertyBase>(GetTgtFn->GetReturnProperty()); RetP && GetTgtFn->ParmsSize > 0)
						{
							TArray<uint8, TInlineAllocator<16>> Parms;
							Parms.SetNumZeroed(GetTgtFn->ParmsSize);
							BindingObj->ProcessEvent(GetTgtFn, Parms.GetData());
							TargetMeshObj = RetP->GetObjectPropertyValue_InContainer(Parms.GetData());
						}
					}
					if (!TargetMeshObj)
					{
						if (const FObjectPropertyBase* TgtProp = FindFProperty<FObjectPropertyBase>(BindingObj->GetClass(), TEXT("TargetSkeletalMesh")))
						{
							TargetMeshObj = TgtProp->GetObjectPropertyValue_InContainer(BindingObj);
						}
					}

					const bool bTargetsModifiedMesh =
						(bModifiedBody && TargetMeshObj == BodyMesh) ||
						(bModifiedFace && TargetMeshObj == FaceMesh);
					if (!bTargetsModifiedMesh) continue;

					ProcessedBindings.Add(BindingObj);
					Report.InvalidatedGroomBindingNames.AddUnique(BindingObj->GetName());
					if (SeamDiffInternal::CanMutateAssetInMemory(BindingObj))
					{
						bool bRebuiltThisBinding = false;
						if (bHasGroomHooks && GroomHooks.RebuildBindingAndRefreshComponent != nullptr)
						{
							bRebuiltThisBinding = GroomHooks.RebuildBindingAndRefreshComponent(BindingObj, nullptr);
						}
						else if (UFunction* BuildFn = BindingObj->GetClass()->FindFunctionByName(TEXT("Build")))
						{
							// UE 5.9 UGroomBindingAsset::Build UFUNCTION takes FOnGroomBindingAssetBuildComplete CompletionDelegate (ParmsSize > 0).
							BindingObj->Modify();
							TArray<uint8> Parms;
							if (BuildFn->ParmsSize > 0)
							{
								Parms.SetNumZeroed(BuildFn->ParmsSize);
								for (TFieldIterator<FProperty> It(BuildFn); It; ++It)
								{
									It->InitializeValue_InContainer(Parms.GetData());
								}
							}
							BindingObj->ProcessEvent(BuildFn, Parms.Num() > 0 ? Parms.GetData() : nullptr);
							if (BuildFn->ParmsSize > 0)
							{
								for (TFieldIterator<FProperty> It(BuildFn); It; ++It)
								{
									It->DestroyValue_InContainer(Parms.GetData());
								}
							}
							FAssetCompilingManager::Get().FinishCompilationForObjects({ BindingObj });
							BindingObj->MarkPackageDirty();
							bRebuiltThisBinding = true;
						}
						if (bRebuiltThisBinding)
						{
							RebuiltBindings.Add(BindingObj);
							++Report.RebuiltGroomBindingCount;
							if (bSaveModifiedAssets)
							{
								SaveAssetPkg(BindingObj);
							}
						}
					}
				}
				if (Report.RebuiltGroomBindingCount > 0)
				{
					for (UActorComponent* GroomCompObj : CandidateGroomComps)
					{
						if (!IsValid(GroomCompObj) || !GroomCompObj->IsRegistered()) continue;
						UObject* CompBindObj = nullptr;
						if (const FObjectPropertyBase* BindProp = FindFProperty<FObjectPropertyBase>(GroomCompObj->GetClass(), TEXT("BindingAsset")))
						{
							CompBindObj = BindProp->GetObjectPropertyValue_InContainer(GroomCompObj);
						}
						if (!CompBindObj)
						{
							if (const FObjectPropertyBase* PendingProp = FindFProperty<FObjectPropertyBase>(GroomCompObj->GetClass(), TEXT("BindingAssetBeingLoaded")))
							{
								CompBindObj = PendingProp->GetObjectPropertyValue_InContainer(GroomCompObj);
							}
						}
						if (!CompBindObj || !RebuiltBindings.Contains(CompBindObj)) continue;

						if (bHasGroomHooks && GroomHooks.RebuildBindingAndRefreshComponent != nullptr)
						{
							GroomHooks.RebuildBindingAndRefreshComponent(nullptr, GroomCompObj);
						}
						else
						{
							FComponentReregisterContext Reregister(GroomCompObj);
						}
					}
					FlushRenderingCommands();
				}

				if (bSaveModifiedAssets)
				{
					if (bModifiedBody) SaveAssetPkg(BodyMesh);
					if (bModifiedFace) SaveAssetPkg(FaceMesh);
				}
			}
		}

		if (bSaveModifiedAssets)
		{
			for (UMaterialInstanceConstant* Mic : ModifiedBodyMics)
			{
				SaveAssetPkg(Mic);
			}
		}
#endif // WITH_EDITOR

		const bool bDidAnyFix = (Report.WeldedLodCount > 0 || Report.TotalCopiedSkinWeightVertices > 0 ||
			Report.bDisabledContactShadows || Report.bSyncedTickGroupAndDisabledURO || Report.bUnifiedSubsurfaceProfile);
		Report.bSuccess = bDidAnyFix && FailedSaveAssets.IsEmpty();
		const FString SaveFailSuffix = FailedSaveAssets.IsEmpty()
			? FString()
			: FString::Printf(TEXT(" | SAVE_FAILED=[%s]"), *FString::Join(FailedSaveAssets, TEXT(", ")));
		const FString GroomSuffix = Report.InvalidatedGroomBindingNames.IsEmpty()
			? FString()
			: FString::Printf(TEXT(" | GroomBindingsRebuilt=%d/%d [%s]"),
				Report.RebuiltGroomBindingCount,
				Report.InvalidatedGroomBindingNames.Num(),
				*FString::Join(Report.InvalidatedGroomBindingNames, TEXT(", ")));
		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — SeamFix] %s <-> %s (%s) | WeldedLODs=%d SeamVerts=%d FeatheredInterior=%d CopiedWeights=%d | MaxClosedGap=%.2fmm MaxPreWeldNormDiv=%.1fdeg | ContactShadowOff=%s TickSyncUROOff=%s SssUnified=%s%s%s"),
			*BodyComponent->GetName(),
			*FaceComponent->GetName(),
			Report.bSuccess ? TEXT("OK") : (FailedSaveAssets.IsEmpty() ? TEXT("NO_OP") : TEXT("SAVE_FAILED")),
			Report.WeldedLodCount,
			Report.TotalWeldedBoundaryVertices,
			Report.TotalFeatheredInteriorVertices,
			Report.TotalCopiedSkinWeightVertices,
			Report.MaxClosedPositionGapMm,
			Report.MaxPreWeldNormalDivergenceDeg,
			Report.bDisabledContactShadows ? TEXT("YES") : TEXT("NO"),
			Report.bSyncedTickGroupAndDisabledURO ? TEXT("YES") : TEXT("NO"),
			Report.bUnifiedSubsurfaceProfile ? TEXT("YES") : TEXT("NO"),
			*GroomSuffix,
			*SaveFailSuffix);
		return Report;
	}

	// =========================================================================
	// MetaHuman Baked Skin Texture Seam Audit & AutoFix (UE 5.9 Known Issue)
	// =========================================================================

	namespace BakedSkinSeamDetail
	{
#if WITH_EDITOR
		static bool CanMutateUserAsset(const UObject* Asset)
		{
			return SeamDiffInternal::CanMutateAssetInMemory(Asset);
		}

		static bool SavePackageIfUserAsset(UObject* Asset)
		{
			if (!SeamDiffInternal::CanSaveAssetToDisk(Asset)) return false;
			UPackage* Pkg = Asset->GetOutermost();
			FString Filename;
			if (!FPackageName::TryConvertLongPackageNameToFilename(Pkg->GetName(), Filename, FPackageName::GetAssetPackageExtension()))
			{
				return false;
			}
			FSavePackageArgs SaveArgs;
			SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
			return UPackage::SavePackage(Pkg, Asset, *Filename, SaveArgs);
		}
#endif // WITH_EDITOR

		static bool IsSkinMaterialSlotName(const FString& SlotOrMatName)
		{
			return SeamDiffInternal::IsSkinMaterialSlotName(SlotOrMatName);
		}

		static bool IsSupportedSkinTextureCompression(const UTexture2D* Tex)
		{
			return Tex && (Tex->CompressionSettings == TC_Default || Tex->CompressionSettings == TC_BC7);
		}

		static bool IsSkinColorOrScatterParam(const FName ParamName, const UTexture2D* Tex)
		{
			if (!IsSupportedSkinTextureCompression(Tex)) return false;
			const FString PLower = ParamName.ToString().ToLower();
			const FString TLower = Tex->GetName().ToLower();
			auto HasExcludedKeyword = [](const FString& S) -> bool
			{
				// Token-aware AO check so character names containing "ao" (e.g. Naomi, Paolo, Tao, Chaos) are not excluded.
				const bool bIsAo =
					S == TEXT("ao") ||
					S.Contains(TEXT("_ao")) ||
					S.Contains(TEXT("ao_")) ||
					S.Contains(TEXT(" ao")) ||
					S.Contains(TEXT("ao ")) ||
					S.Contains(TEXT("materialao")) ||
					S.Contains(TEXT("ambientocclusion")) ||
					S.Contains(TEXT("occlusion"));
				return S.Contains(TEXT("normal")) || S.Contains(TEXT("rough")) || S.Contains(TEXT("cavity")) ||
					S.Contains(TEXT("mask")) || bIsAo || S.Contains(TEXT("underwear")) ||
					S.Contains(TEXT("spec")) || S.Contains(TEXT("metallic")) || S.Contains(TEXT("opacity")) ||
					S.Contains(TEXT("makeup")) || S.Contains(TEXT("tattoo")) || S.Contains(TEXT("wrinkle")) ||
					S.Contains(TEXT("detail")) || S.Contains(TEXT("_n_")) || S.EndsWith(TEXT("_n"));
			};
			if (HasExcludedKeyword(PLower) || HasExcludedKeyword(TLower))
			{
				return false;
			}
			return PLower.Contains(TEXT("color")) || PLower.Contains(TEXT("base")) || PLower.Contains(TEXT("albedo")) ||
				PLower.Contains(TEXT("scatter")) || PLower.Contains(TEXT("skin")) ||
				TLower.Contains(TEXT("_bc")) || TLower.Contains(TEXT("scatter")) || TLower.Contains(TEXT("basecolor"));
		}

		struct FTextureUvUser
		{
			USkeletalMeshComponent* Comp = nullptr;
			int32 MaterialIndex = INDEX_NONE;

			bool operator==(const FTextureUvUser& Other) const
			{
				return Comp == Other.Comp && MaterialIndex == Other.MaterialIndex;
			}
		};

		struct FCollectedSkinTexture
		{
			UTexture2D* Texture = nullptr;
			FString FirstComponentName;
			FString FirstMaterialName;
			FString FirstParameterName;
			TArray<FTextureUvUser> Users;
		};

		static void CollectSkinTexturesForComponents(
			USkeletalMeshComponent* BodyComponent,
			USkeletalMeshComponent* FaceComponent,
			TArray<FCollectedSkinTexture>& OutCollected)
		{
			OutCollected.Reset();
			TMap<UTexture2D*, int32> TexToIndex;

			auto CollectFromComponent = [&](USkeletalMeshComponent* Comp)
			{
				if (!Comp) return;
				const int32 NumMats = Comp->GetNumMaterials();
				const TArray<FName> SlotNames = Comp->GetMaterialSlotNames();
				for (int32 m = 0; m < NumMats; ++m)
				{
					UMaterialInterface* Mat = Comp->GetMaterial(m);
					if (!Mat) continue;
					const FString SlotStr = SlotNames.IsValidIndex(m) ? SlotNames[m].ToString() : FString::Printf(TEXT("Slot%d"), m);
					const UMaterialInstanceDynamic* AsMid = Cast<UMaterialInstanceDynamic>(Mat);
					const FString ParentName = (AsMid && AsMid->Parent) ? AsMid->Parent->GetName() : FString();
					if (!IsSkinMaterialSlotName(SlotStr) ||
						!IsSkinMaterialSlotName(Mat->GetName()) ||
						(!ParentName.IsEmpty() && !IsSkinMaterialSlotName(ParentName)))
					{
						continue;
					}
					TArray<FMaterialParameterInfo> TexParams;
					TArray<FGuid> TexGuids;
					Mat->GetAllTextureParameterInfo(TexParams, TexGuids);
					for (const FMaterialParameterInfo& ParamInfo : TexParams)
					{
						UTexture* RawTex = nullptr;
						if (!Mat->GetTextureParameterValue(ParamInfo, RawTex) || !RawTex) continue;
						UTexture2D* Tex2D = Cast<UTexture2D>(RawTex);
						if (!Tex2D || !IsSkinColorOrScatterParam(ParamInfo.Name, Tex2D)) continue;

						if (const int32* ExistingIdx = TexToIndex.Find(Tex2D))
						{
							OutCollected[*ExistingIdx].Users.AddUnique({ Comp, m });
						}
						else
						{
							const int32 NewIdx = OutCollected.AddDefaulted();
							FCollectedSkinTexture& Entry = OutCollected[NewIdx];
							Entry.Texture = Tex2D;
							Entry.FirstComponentName = Comp->GetName();
							Entry.FirstMaterialName = Mat->GetName();
							Entry.FirstParameterName = ParamInfo.Name.ToString();
							Entry.Users.Add({ Comp, m });
							TexToIndex.Add(Tex2D, NewIdx);
						}
					}
				}
			};

			CollectFromComponent(BodyComponent);
			CollectFromComponent(FaceComponent);
		}

		// Shared seam-bleed decision used by BOTH Audit and AutoFix so they always agree:
		// Flags when total black gutter exceeds MaxAllowedBlackGutterPercent (with >= 1 border-adjacent pixel)
		// OR when a multi-pixel black UV gutter strip borders valid skin islands (even if total black % < 0.5%).
		static bool DoesTextureNeedGutterDilation(
			int32 Width,
			int32 Height,
			float BlackGutterPercent,
			int32 BorderBlackAdjacentPixels,
			float MaxAllowedBlackGutterPercent)
		{
			if (BorderBlackAdjacentPixels <= 0)
			{
				return false;
			}
			if (BlackGutterPercent > MaxAllowedBlackGutterPercent)
			{
				return true;
			}
			const int32 BorderStripThresholdPx = FMath::Clamp(FMath::Min(Width, Height) / 128, 4, 16);
			return BorderBlackAdjacentPixels >= BorderStripThresholdPx;
		}

#if WITH_EDITOR && WITH_EDITORONLY_DATA
		// Conservative OR-box downsample of a UV occupancy mask from (SrcW, SrcH) to (DstW, DstH) for mip >= 1 protection.
		static void DownsampleUvMask(
			const TArray<uint8>& SrcMask,
			int32 SrcW,
			int32 SrcH,
			int32 DstW,
			int32 DstH,
			TArray<uint8>& OutDstMask)
		{
			OutDstMask.SetNumZeroed(DstW * DstH);
			if (SrcW <= 0 || SrcH <= 0 || DstW <= 0 || DstH <= 0 || SrcMask.Num() != SrcW * SrcH)
			{
				return;
			}
			for (int32 dy = 0; dy < DstH; ++dy)
			{
				const int32 sy0 = (dy * SrcH) / DstH;
				const int32 syEnd = FMath::Min(SrcH, FMath::Max(sy0 + 1, ((dy + 1) * SrcH + DstH - 1) / DstH));
				for (int32 dx = 0; dx < DstW; ++dx)
				{
					const int32 sx0 = (dx * SrcW) / DstW;
					const int32 sxEnd = FMath::Min(SrcW, FMath::Max(sx0 + 1, ((dx + 1) * SrcW + DstW - 1) / DstW));
					uint8 Occupied = 0;
					for (int32 sy = sy0; sy < syEnd && !Occupied; ++sy)
					{
						const int32 SRow = sy * SrcW;
						for (int32 sx = sx0; sx < sxEnd; ++sx)
						{
							if (SrcMask[SRow + sx] != 0)
							{
								Occupied = 1;
								break;
							}
						}
					}
					OutDstMask[dy * DstW + dx] = Occupied;
				}
			}
		}

		// Rasterizes the UNION of UV0 triangles across all (Comp, MaterialIndex) users referencing Tex into OutUvOccupiedMask
		// so shared skin textures never mistake another slot/component's dark interior texels for black UV gutters.
		static bool BuildUv0OccupancyMaskForUsers(
			const TArray<FTextureUvUser>& Users,
			const UTexture2D* Tex,
			int32 Width,
			int32 Height,
			TArray<uint8>& OutUvOccupiedMask)
		{
			OutUvOccupiedMask.Reset();
			if (Users.IsEmpty() || Width <= 4 || Height <= 4) return false;

			const bool bWrapU = !Tex || (Tex->GetTextureAddressX() == TA_Wrap);
			const bool bWrapV = !Tex || (Tex->GetTextureAddressY() == TA_Wrap);
			const double MaxW = static_cast<double>(Width - 1);
			const double MaxH = static_cast<double>(Height - 1);

			OutUvOccupiedMask.SetNumZeroed(Width * Height);
			int64 TotalCoveredPx = 0;

			auto RasterizeUvTri = [&](const FVector2D& U0, const FVector2D& U1, const FVector2D& U2)
			{
				if (!FMath::IsFinite(U0.X) || !FMath::IsFinite(U0.Y) ||
					!FMath::IsFinite(U1.X) || !FMath::IsFinite(U1.Y) ||
					!FMath::IsFinite(U2.X) || !FMath::IsFinite(U2.Y))
				{
					return;
				}

				const double CentroidTileU = FMath::FloorToDouble((U0.X + U1.X + U2.X) / 3.0);
				const double CentroidTileV = FMath::FloorToDouble((U0.Y + U1.Y + U2.Y) / 3.0);

				double MinTileU = bWrapU ? CentroidTileU : 0.0;
				int32 NumTilesU = 1;
				if (bWrapU)
				{
					const double LoU = FMath::FloorToDouble(FMath::Min3(U0.X, U1.X, U2.X));
					const double HiU = FMath::FloorToDouble(FMath::Max3(U0.X, U1.X, U2.X));
					const double SpanU = HiU - LoU;
					if (SpanU >= 0.0 && SpanU <= 3.0)
					{
						MinTileU = LoU;
						NumTilesU = FMath::Clamp(FMath::FloorToInt32(SpanU) + 1, 1, 4);
					}
					else
					{
						MinTileU = CentroidTileU - 1.0;
						NumTilesU = 4;
					}
				}

				double MinTileV = bWrapV ? CentroidTileV : 0.0;
				int32 NumTilesV = 1;
				if (bWrapV)
				{
					const double LoV = FMath::FloorToDouble(FMath::Min3(U0.Y, U1.Y, U2.Y));
					const double HiV = FMath::FloorToDouble(FMath::Max3(U0.Y, U1.Y, U2.Y));
					const double SpanV = HiV - LoV;
					if (SpanV >= 0.0 && SpanV <= 3.0)
					{
						MinTileV = LoV;
						NumTilesV = FMath::Clamp(FMath::FloorToInt32(SpanV) + 1, 1, 4);
					}
					else
					{
						MinTileV = CentroidTileV - 1.0;
						NumTilesV = 4;
					}
				}

				for (int32 tv = 0; tv < NumTilesV; ++tv)
				{
					const double TileV = MinTileV + static_cast<double>(tv);
					const double Y0 = (U0.Y - TileV) * static_cast<double>(Height) - 0.5;
					const double Y1 = (U1.Y - TileV) * static_cast<double>(Height) - 0.5;
					const double Y2 = (U2.Y - TileV) * static_cast<double>(Height) - 0.5;
					const double TriMinY = FMath::Min3(Y0, Y1, Y2);
					const double TriMaxY = FMath::Max3(Y0, Y1, Y2);
					if (TriMaxY < 0.0 || TriMinY > MaxH) continue;

					for (int32 tu = 0; tu < NumTilesU; ++tu)
					{
						const double TileU = MinTileU + static_cast<double>(tu);
						const double X0 = (U0.X - TileU) * static_cast<double>(Width) - 0.5;
						const double X1 = (U1.X - TileU) * static_cast<double>(Width) - 0.5;
						const double X2 = (U2.X - TileU) * static_cast<double>(Width) - 0.5;
						const double TriMinX = FMath::Min3(X0, X1, X2);
						const double TriMaxX = FMath::Max3(X0, X1, X2);
						if (TriMaxX < 0.0 || TriMinX > MaxW) continue;

						const double Area = (X1 - X0) * (Y2 - Y0) - (Y1 - Y0) * (X2 - X0);
						if (!FMath::IsFinite(Area) || FMath::Abs(Area) < 1.0e-5) continue;
						const double InvArea = 1.0 / Area;

						// Clamp in double BEFORE FloorToInt32/CeilToInt32 to eliminate int32 overflow UB on out-of-range UVs.
						const int32 MinX = FMath::FloorToInt32(FMath::Clamp(TriMinX, 0.0, MaxW));
						const int32 MaxX = FMath::CeilToInt32(FMath::Clamp(TriMaxX, 0.0, MaxW));
						const int32 MinY = FMath::FloorToInt32(FMath::Clamp(TriMinY, 0.0, MaxH));
						const int32 MaxY = FMath::CeilToInt32(FMath::Clamp(TriMaxY, 0.0, MaxH));

						for (int32 Py = MinY; Py <= MaxY; ++Py)
						{
							const int32 Row = Py * Width;
							for (int32 Px = MinX; Px <= MaxX; ++Px)
							{
								const double W0 = ((X1 - Px) * (Y2 - Py) - (Y1 - Py) * (X2 - Px)) * InvArea;
								const double W1 = ((X2 - Px) * (Y0 - Py) - (Y2 - Py) * (X0 - Px)) * InvArea;
								const double W2 = 1.0 - W0 - W1;
								if (W0 >= -1.0e-4 && W1 >= -1.0e-4 && W2 >= -1.0e-4)
								{
									if (OutUvOccupiedMask[Row + Px] == 0)
									{
										OutUvOccupiedMask[Row + Px] = 1;
										++TotalCoveredPx;
									}
								}
							}
						}
					}
				}
			};

			for (const FTextureUvUser& User : Users)
			{
				if (!User.Comp) continue;
				USkeletalMesh* SkelMesh = User.Comp->GetSkeletalMeshAsset();
				if (!SkelMesh) continue;

				const int32 TargetMaterialIndex = User.MaterialIndex;
				const TArray<FSkeletalMaterial>& Mats = SkelMesh->GetMaterials();

				auto IsSkinMatEntry = [&](int32 MatIdx) -> bool
				{
					if (!Mats.IsValidIndex(MatIdx)) return true;
					if (!IsSkinMaterialSlotName(Mats[MatIdx].MaterialSlotName.ToString())) return false;
					if (!Mats[MatIdx].ImportedMaterialSlotName.IsNone() && !IsSkinMaterialSlotName(Mats[MatIdx].ImportedMaterialSlotName.ToString()))
					{
						return false;
					}
					return true;
				};

				bool bUserRasterizedAnyTri = false;

				// Scan LODs from finest to coarsest until this user's material slot is matched & rasterized.
				// Note: LODMaterialMap is indexed by built RenderSection (including chunked sections), NEVER by
				// FMeshDescription PolygonGroup ordinal. Evaluate each LOD completely before advancing to coarser
				// LODs: prefer section-indexed RenderData for that LOD when LODMaterialMap is populated, and fall
				// back to FMeshDescription / RenderData for that same LOD so LOD 0 is never skipped for LOD 1!
				const FSkeletalMeshRenderData* RD = SkelMesh->GetResourceForRendering();
				const int32 NumLODs = FMath::Max(SkelMesh->GetLODNum(), RD ? RD->LODRenderData.Num() : 0);

				auto TryRasterizeRenderDataLod = [&](int32 LODIndex, bool& bOutRenderDataReadable) -> bool
				{
					bOutRenderDataReadable = false;
					if (!RD || !RD->LODRenderData.IsValidIndex(LODIndex)) return false;
					const FSkeletalMeshLODRenderData& LodData = RD->LODRenderData[LODIndex];
					const FSkeletalMeshLODInfo* LodInfo = SkelMesh->GetLODInfo(LODIndex);
					const TArray<int32>* LodMaterialMap = LodInfo ? &LodInfo->LODMaterialMap : nullptr;

					const FStaticMeshVertexBuffer& SMVB = LodData.StaticVertexBuffers.StaticMeshVertexBuffer;
					const uint32 NumV = SMVB.GetNumVertices();
					if (NumV == 0 || SMVB.GetNumTexCoords() == 0 || SMVB.GetTexCoordData() == nullptr ||
						!IsMultiSizeIndexContainerCPUAccessible(LodData.MultiSizeIndexContainer))
					{
						return false;
					}

					bOutRenderDataReadable = true;
					TArray<uint32> Indices;
					LodData.MultiSizeIndexContainer.GetIndexBuffer(Indices);
					bool bMatchedThisLod = false;
					for (int32 SectionIndex = 0; SectionIndex < LodData.RenderSections.Num(); ++SectionIndex)
					{
						const FSkelMeshRenderSection& Sec = LodData.RenderSections[SectionIndex];
						const int32 EffectiveMatIdx =
							(LodMaterialMap && LodMaterialMap->IsValidIndex(SectionIndex) && Mats.IsValidIndex((*LodMaterialMap)[SectionIndex]))
							? (*LodMaterialMap)[SectionIndex]
							: static_cast<int32>(Sec.MaterialIndex);

						if (TargetMaterialIndex != INDEX_NONE && EffectiveMatIdx != TargetMaterialIndex) continue;
						if (TargetMaterialIndex == INDEX_NONE && !IsSkinMatEntry(EffectiveMatIdx)) continue;

						const uint32 StartI = Sec.BaseIndex;
						const uint32 EndI = FMath::Min<uint32>(static_cast<uint32>(Indices.Num()), StartI + Sec.NumTriangles * 3u);
						for (uint32 i = StartI; i + 2 < EndI; i += 3)
						{
							const uint32 I0 = Indices[i], I1 = Indices[i + 1], I2 = Indices[i + 2];
							if (I0 < NumV && I1 < NumV && I2 < NumV)
							{
								RasterizeUvTri(FVector2D(SMVB.GetVertexUV(I0, 0)), FVector2D(SMVB.GetVertexUV(I1, 0)), FVector2D(SMVB.GetVertexUV(I2, 0)));
								bMatchedThisLod = true;
							}
						}
					}
					return bMatchedThisLod;
				};

				for (int32 LODIndex = 0; LODIndex < NumLODs && !bUserRasterizedAnyTri; ++LODIndex)
				{
					const FSkeletalMeshLODInfo* LodInfo = SkelMesh->GetLODInfo(LODIndex);
					const TArray<int32>* LodMaterialMap = LodInfo ? &LodInfo->LODMaterialMap : nullptr;
					const bool bHasLodMaterialMap = (LodMaterialMap && LodMaterialMap->Num() > 0);

					if (bHasLodMaterialMap)
					{
						bool bRenderDataReadable = false;
						if (TryRasterizeRenderDataLod(LODIndex, bRenderDataReadable))
						{
							bUserRasterizedAnyTri = true;
							break;
						}
						// When LODMaterialMap is populated and RenderData is CPU-readable, RenderData is
						// authoritative for this LOD's post-remap slot assignments; do NOT fall through to
						// pre-remap FMeshDescription slot names on this same LOD!
						if (bRenderDataReadable)
						{
							continue;
						}
					}

					if (SkelMesh->HasMeshDescription(LODIndex))
					{
						if (const FMeshDescription* MD = SkelMesh->GetMeshDescription(LODIndex))
						{
							FStaticMeshConstAttributes StaticAttrs(*MD);
							TVertexInstanceAttributesConstRef<FVector2f> UVs = StaticAttrs.GetVertexInstanceUVs();
							TPolygonGroupAttributesConstRef<FName> SlotNames = StaticAttrs.GetPolygonGroupMaterialSlotNames();
							if (UVs.IsValid() && UVs.GetNumChannels() > 0)
							{
								for (const FPolygonGroupID PG : MD->PolygonGroups().GetElementIDs())
								{
									const FName PgSlot = SlotNames.IsValid() ? SlotNames[PG] : NAME_None;
									int32 EffectiveMatIdx = INDEX_NONE;
									if (!PgSlot.IsNone())
									{
										for (int32 m = 0; m < Mats.Num(); ++m)
										{
											if (Mats[m].MaterialSlotName == PgSlot || Mats[m].ImportedMaterialSlotName == PgSlot)
											{
												EffectiveMatIdx = m;
												break;
											}
										}
									}

									bool bMatchesTarget = false;
									if (TargetMaterialIndex != INDEX_NONE)
									{
										if (EffectiveMatIdx != INDEX_NONE)
										{
											bMatchesTarget = (EffectiveMatIdx == TargetMaterialIndex);
										}
										else if (Mats.IsValidIndex(TargetMaterialIndex) && !PgSlot.IsNone())
										{
											bMatchesTarget = (PgSlot == Mats[TargetMaterialIndex].MaterialSlotName ||
												PgSlot == Mats[TargetMaterialIndex].ImportedMaterialSlotName);
										}
									}
									else
									{
										bMatchesTarget = (EffectiveMatIdx != INDEX_NONE)
											? IsSkinMatEntry(EffectiveMatIdx)
											: IsSkinMaterialSlotName(PgSlot.ToString());
									}

									if (!bMatchesTarget) continue;

									for (const FTriangleID TID : MD->GetPolygonGroupTriangles(PG))
									{
										const TArrayView<const FVertexInstanceID> Insts = MD->GetTriangleVertexInstances(TID);
										if (Insts.Num() != 3) continue;
										RasterizeUvTri(FVector2D(UVs.Get(Insts[0], 0)), FVector2D(UVs.Get(Insts[1], 0)), FVector2D(UVs.Get(Insts[2], 0)));
										bUserRasterizedAnyTri = true;
									}
								}
							}
						}
					}

					if (!bUserRasterizedAnyTri && !bHasLodMaterialMap)
					{
						bool bUnusedReadable = false;
						if (TryRasterizeRenderDataLod(LODIndex, bUnusedReadable))
						{
							bUserRasterizedAnyTri = true;
						}
					}
				}
			}

			// Require meaningful UV coverage (>= 1% of image) so degenerate/zero-UV synthetic meshes fall back to image-based exterior gutter detection.
			if (TotalCoveredPx < static_cast<int64>(Width) * static_cast<int64>(Height) / 100)
			{
				OutUvOccupiedMask.Reset();
				return false;
			}
			return true;
		}

		// Builds ValidMask (1 = valid/protected pixel, 0 = unpadded black UV gutter pixel) for a BGRA8 mip buffer.
		static int32 BuildGutterValidMask(
			const uint8* MipBytes,
			int32 Width,
			int32 Height,
			const TArray<uint8>* OptionalUvOccupiedMask,
			TArray<uint8>& OutValidMask)
		{
			const int32 NumPixels = Width * Height;
			OutValidMask.SetNumUninitialized(NumPixels);
			const bool bHasUvMask = (OptionalUvOccupiedMask && OptionalUvOccupiedMask->Num() == NumPixels);

			int32 BlackCount = 0;
			if (bHasUvMask)
			{
				for (int32 i = 0; i < NumPixels; ++i)
				{
					const uint8* Px = MipBytes + static_cast<SIZE_T>(i) * 4u;
					const bool bIsDark = (Px[0] <= 2 && Px[1] <= 2 && Px[2] <= 2);
					const bool bValid = (!bIsDark) || ((*OptionalUvOccupiedMask)[i] != 0);
					OutValidMask[i] = bValid ? 1 : 0;
					BlackCount += bValid ? 0 : 1;
				}
				return BlackCount;
			}

			// No UV mask available: protect isolated interior dark regions by only flagging dark pixels
			// connected to the texture border (true exterior UV gutter), never small dark interior spots!
			TArray<uint8> IsDarkMask;
			IsDarkMask.SetNumUninitialized(NumPixels);
			for (int32 i = 0; i < NumPixels; ++i)
			{
				const uint8* Px = MipBytes + static_cast<SIZE_T>(i) * 4u;
				IsDarkMask[i] = (Px[0] <= 2 && Px[1] <= 2 && Px[2] <= 2) ? 1 : 0;
				OutValidMask[i] = 1;
			}

			TArray<int32> Queue;
			Queue.Reserve(Width * 4);
			auto SeedBorder = [&](int32 Idx)
			{
				if (IsDarkMask[Idx] && OutValidMask[Idx])
				{
					OutValidMask[Idx] = 0;
					++BlackCount;
					Queue.Add(Idx);
				}
			};
			for (int32 x = 0; x < Width; ++x)
			{
				SeedBorder(x);
				SeedBorder((Height - 1) * Width + x);
			}
			for (int32 y = 1; y < Height - 1; ++y)
			{
				SeedBorder(y * Width);
				SeedBorder(y * Width + (Width - 1));
			}

			int32 Head = 0;
			while (Head < Queue.Num())
			{
				const int32 Cur = Queue[Head++];
				const int32 x = Cur % Width;
				const int32 y = Cur / Width;
				const int32 Neigh[4] = {
					(x > 0) ? (Cur - 1) : -1,
					(x + 1 < Width) ? (Cur + 1) : -1,
					(y > 0) ? (Cur - Width) : -1,
					(y + 1 < Height) ? (Cur + Width) : -1
				};
				for (int32 k = 0; k < 4; ++k)
				{
					const int32 N = Neigh[k];
					if (N >= 0 && IsDarkMask[N] && OutValidMask[N])
					{
						OutValidMask[N] = 0;
						++BlackCount;
						Queue.Add(N);
					}
				}
			}
			return BlackCount;
		}
#endif // WITH_EDITOR && WITH_EDITORONLY_DATA

		static bool InspectTextureBlackGutter(
			UTexture2D* Tex,
			const TArray<FTextureUvUser>& Users,
			int32& OutWidth,
			int32& OutHeight,
			float& OutBlackPercent,
			int32& OutBorderBlackAdjacentPixels,
			TArray<uint8>* OutOptionalMip0UvMask = nullptr)
		{
			OutWidth = 0;
			OutHeight = 0;
			OutBlackPercent = 0.0f;
			OutBorderBlackAdjacentPixels = 0;
			if (OutOptionalMip0UvMask) OutOptionalMip0UvMask->Reset();
			if (!Tex) return false;
#if !(WITH_EDITOR && WITH_EDITORONLY_DATA)
			return false;
#else
			FTextureCompilingManager::Get().FinishCompilation({ Tex });
			FTextureSource& Source = Tex->Source;
			if (!Source.IsValid() || Source.GetFormat() != TSF_BGRA8 || Source.GetNumBlocks() != 1 || Source.GetNumSlices() != 1 || Source.GetNumLayers() != 1)
			{
				return false;
			}
			const int64 SizeX64 = Source.GetSizeX();
			const int64 SizeY64 = Source.GetSizeY();
			if (SizeX64 <= 4 || SizeY64 <= 4 || SizeX64 > 16384 || SizeY64 > 16384)
			{
				return false;
			}
			OutWidth = static_cast<int32>(SizeX64);
			OutHeight = static_cast<int32>(SizeY64);
			const int32 NumPixels = OutWidth * OutHeight;

			const uint8* Mip0 = Source.LockMipReadOnly(0);
			if (!Mip0) return false;

			TArray<uint8> UvOccupiedMask;
			const bool bHasUv = BuildUv0OccupancyMaskForUsers(Users, Tex, OutWidth, OutHeight, UvOccupiedMask);
			TArray<uint8> ValidMask;
			const int32 BlackCount = BuildGutterValidMask(Mip0, OutWidth, OutHeight, bHasUv ? &UvOccupiedMask : nullptr, ValidMask);

			if (OutOptionalMip0UvMask && bHasUv)
			{
				*OutOptionalMip0UvMask = MoveTemp(UvOccupiedMask);
			}

			OutBlackPercent = 100.0f * static_cast<float>(BlackCount) / static_cast<float>(FMath::Max(1, NumPixels));
			if (BlackCount == 0 || BlackCount == NumPixels)
			{
				Source.UnlockMip(0);
				return true;
			}

			// Count black gutter pixels immediately 4-adjacent to NON-BLACK valid skin pixels (skip zero-contrast
			// dark/black UV island borders such as low-scatter/lash/mouth zones so they never false-trigger bleed!).
			auto IsNonBlackValid = [&ValidMask, Mip0](int32 NIdx) -> bool
			{
				if (!ValidMask[NIdx]) return false;
				const uint8* NPx = Mip0 + static_cast<SIZE_T>(NIdx) * 4u;
				return (NPx[0] > 2 || NPx[1] > 2 || NPx[2] > 2);
			};
			int32 BorderAdjacent = 0;
			for (int32 y = 0; y < OutHeight; ++y)
			{
				const int32 Row = y * OutWidth;
				for (int32 x = 0; x < OutWidth; ++x)
				{
					const int32 Idx = Row + x;
					if (ValidMask[Idx]) continue;
					if ((x > 0 && IsNonBlackValid(Idx - 1)) ||
						(x + 1 < OutWidth && IsNonBlackValid(Idx + 1)) ||
						(y > 0 && IsNonBlackValid(Idx - OutWidth)) ||
						(y + 1 < OutHeight && IsNonBlackValid(Idx + OutWidth)))
					{
						++BorderAdjacent;
					}
				}
			}
			Source.UnlockMip(0);
			OutBorderBlackAdjacentPixels = BorderAdjacent;
			return true;
#endif // WITH_EDITOR && WITH_EDITORONLY_DATA
		}

#if WITH_EDITOR && WITH_EDITORONLY_DATA
		static int32 DilateTexture2DUVGutters(
			UTexture2D* Tex,
			const TArray<FTextureUvUser>& Users,
			int32 MaxDilationPasses)
		{
			if (!Tex || !CanMutateUserAsset(Tex) || !IsSupportedSkinTextureCompression(Tex))
			{
				return 0;
			}

			// Pre-check Mip 0 read-only using the exact same threshold as Audit so clean textures are never locked RW or dirtied.
			int32 CheckW = 0, CheckH = 0, CheckBorderAdj = 0;
			float CheckBlackPct = 0.0f;
			TArray<uint8> CurrUvMask;
			if (!InspectTextureBlackGutter(Tex, Users, CheckW, CheckH, CheckBlackPct, CheckBorderAdj, &CurrUvMask) ||
				!DoesTextureNeedGutterDilation(CheckW, CheckH, CheckBlackPct, CheckBorderAdj, 0.5f))
			{
				return 0;
			}

			FTextureSource& Source = Tex->Source;
			const int32 NumMips = Source.GetNumMips();
			if (NumMips < 1) return 0;

			static constexpr int32 DX[8] = { -1, 0, 1, -1, 1, -1, 0, 1 };
			static constexpr int32 DY[8] = { -1, -1, -1, 0, 0, 1, 1, 1 };

			const bool bHasMip0Uv = (CurrUvMask.Num() == CheckW * CheckH);
			int32 CurrUvW = CheckW;
			int32 CurrUvH = CheckH;

			bool bBeganEdit = false;
			int32 TotalDilated = 0;
			TArray<uint8> PrevDilatedMipBytes;
			int32 PrevDilatedW = 0;
			int32 PrevDilatedH = 0;

			for (int32 MipIdx = 0; MipIdx < NumMips; ++MipIdx)
			{
				const int32 Width = FMath::Max(1, CheckW >> MipIdx);
				const int32 Height = FMath::Max(1, CheckH >> MipIdx);
				const int32 NumPixels = Width * Height;

				if (bHasMip0Uv && MipIdx > 0 && NumPixels > 1)
				{
					TArray<uint8> NextUvMask;
					DownsampleUvMask(CurrUvMask, CurrUvW, CurrUvH, Width, Height, NextUvMask);
					CurrUvMask = MoveTemp(NextUvMask);
					CurrUvW = Width;
					CurrUvH = Height;
				}

				// For pre-mipped sources (NumMips > 1), box-downsample RGB from the clean dilated mip k-1
				// instead of dilating stale pre-baked dark halos at mip 1+, preserving each mip's alpha channel verbatim!
				if (MipIdx > 0 && PrevDilatedMipBytes.Num() == PrevDilatedW * PrevDilatedH * 4 && PrevDilatedW > 0 && PrevDilatedH > 0)
				{
					if (!bBeganEdit)
					{
						Tex->Modify();
						Tex->PreEditChange(nullptr);
						bBeganEdit = true;
					}
					uint8* MipData = Source.LockMip(MipIdx);
					if (MipData)
					{
						for (int32 y = 0; y < Height; ++y)
						{
							const int32 sy0 = (y * PrevDilatedH) / Height;
							const int32 syEnd = FMath::Min(PrevDilatedH, FMath::Max(sy0 + 1, ((y + 1) * PrevDilatedH + Height - 1) / Height));
							for (int32 x = 0; x < Width; ++x)
							{
								const int32 sx0 = (x * PrevDilatedW) / Width;
								const int32 sxEnd = FMath::Min(PrevDilatedW, FMath::Max(sx0 + 1, ((x + 1) * PrevDilatedW + Width - 1) / Width));
								uint32 SumB = 0, SumG = 0, SumR = 0, Cnt = 0;
								for (int32 sy = sy0; sy < syEnd; ++sy)
								{
									for (int32 sx = sx0; sx < sxEnd; ++sx)
									{
										const uint8* SrcPx = PrevDilatedMipBytes.GetData() + static_cast<SIZE_T>(sy * PrevDilatedW + sx) * 4u;
										SumB += SrcPx[0]; SumG += SrcPx[1]; SumR += SrcPx[2];
										++Cnt;
									}
								}
								uint8* DstPx = MipData + static_cast<SIZE_T>(y * Width + x) * 4u;
								if (Cnt > 0)
								{
									DstPx[0] = static_cast<uint8>(SumB / Cnt);
									DstPx[1] = static_cast<uint8>(SumG / Cnt);
									DstPx[2] = static_cast<uint8>(SumR / Cnt);
								}
							}
						}
						if (MipIdx + 1 < NumMips)
						{
							PrevDilatedMipBytes.SetNumUninitialized(NumPixels * 4);
							FMemory::Memcpy(PrevDilatedMipBytes.GetData(), MipData, static_cast<SIZE_T>(NumPixels) * 4u);
							PrevDilatedW = Width;
							PrevDilatedH = Height;
						}
						Source.UnlockMip(MipIdx);
					}
					continue;
				}
				if (NumPixels <= 1) continue;

				// Read-only pre-check per mip: skip mips with 0 black gutter pixels or 0 non-black seed pixels!
				TArray<uint8> ValidMask;
				TArray<uint8> SeedColorMask;
				int32 BlackCount = 0;
				int32 NonBlackSeedCount = 0;
				{
					const uint8* RoData = Source.LockMipReadOnly(MipIdx);
					if (!RoData) continue;
					BlackCount = BuildGutterValidMask(RoData, Width, Height, bHasMip0Uv ? &CurrUvMask : nullptr, ValidMask);
					SeedColorMask.SetNumZeroed(NumPixels);
					for (int32 i = 0; i < NumPixels; ++i)
					{
						if (ValidMask[i])
						{
							const uint8* Px = RoData + static_cast<SIZE_T>(i) * 4u;
							if (Px[0] > 2 || Px[1] > 2 || Px[2] > 2)
							{
								SeedColorMask[i] = 1;
								++NonBlackSeedCount;
							}
						}
					}
					Source.UnlockMip(MipIdx);
				}
				if (BlackCount == 0 || BlackCount == NumPixels || NonBlackSeedCount == 0)
				{
					continue;
				}

				if (!bBeganEdit)
				{
					Tex->Modify();
					Tex->PreEditChange(nullptr);
					bBeganEdit = true;
				}

				uint8* MipData = Source.LockMip(MipIdx);
				if (!MipData) continue;

				TArray<uint8> QueuedMask;
				QueuedMask.SetNumZeroed(NumPixels);
				TArray<int32> CurrentFrontier;
				TArray<int32> NextFrontier;
				CurrentFrontier.Reserve(Width * 8);
				NextFrontier.Reserve(Width * 8);

				// Seed BFS strictly from non-black valid skin texels so dark UV-island borders never dilate (0,0,0) into gutters.
				for (int32 y = 0; y < Height; ++y)
				{
					const int32 Row = y * Width;
					for (int32 x = 0; x < Width; ++x)
					{
						const int32 Idx = Row + x;
						if (ValidMask[Idx]) continue;
						for (int32 d = 0; d < 8; ++d)
						{
							const int32 nx = x + DX[d];
							const int32 ny = y + DY[d];
							if (nx >= 0 && nx < Width && ny >= 0 && ny < Height && SeedColorMask[ny * Width + nx])
							{
								QueuedMask[Idx] = 1;
								CurrentFrontier.Add(Idx);
								break;
							}
						}
					}
				}

				TArray<uint32> PendingColors;
				const int32 SafePasses = (MaxDilationPasses <= 0) ? (Width + Height) : FMath::Clamp(MaxDilationPasses, 1, 4096);
				for (int32 Pass = 0; Pass < SafePasses && !CurrentFrontier.IsEmpty(); ++Pass)
				{
					PendingColors.SetNumUninitialized(CurrentFrontier.Num(), EAllowShrinking::No);
					for (int32 f = 0; f < CurrentFrontier.Num(); ++f)
					{
						const int32 Idx = CurrentFrontier[f];
						const int32 x = Idx % Width;
						const int32 y = Idx / Width;
						uint32 SumB = 0, SumG = 0, SumR = 0, Cnt = 0;
						for (int32 d = 0; d < 8; ++d)
						{
							const int32 nx = x + DX[d];
							const int32 ny = y + DY[d];
							if (nx >= 0 && nx < Width && ny >= 0 && ny < Height)
							{
								const int32 nIdx = ny * Width + nx;
								if (SeedColorMask[nIdx])
								{
									const uint8* NPx = MipData + static_cast<SIZE_T>(nIdx) * 4u;
									SumB += NPx[0]; SumG += NPx[1]; SumR += NPx[2];
									++Cnt;
								}
							}
						}
						const uint32 B = Cnt ? (SumB / Cnt) : 0u;
						const uint32 G = Cnt ? (SumG / Cnt) : 0u;
						const uint32 R = Cnt ? (SumR / Cnt) : 0u;
						PendingColors[f] = B | (G << 8) | (R << 16);
					}

					NextFrontier.Reset();
					for (int32 f = 0; f < CurrentFrontier.Num(); ++f)
					{
						const int32 Idx = CurrentFrontier[f];
						uint8* Px = MipData + static_cast<SIZE_T>(Idx) * 4u;
						const uint32 Packed = PendingColors[f];
						const uint8 NewB = static_cast<uint8>(Packed & 0xFFu);
						const uint8 NewG = static_cast<uint8>((Packed >> 8) & 0xFFu);
						const uint8 NewR = static_cast<uint8>((Packed >> 16) & 0xFFu);
						// RGB-only dilation: preserve Px[3] (alpha/mask channel) verbatim!
						if (Px[0] != NewB || Px[1] != NewG || Px[2] != NewR)
						{
							Px[0] = NewB;
							Px[1] = NewG;
							Px[2] = NewR;
							++TotalDilated;
						}
						ValidMask[Idx] = 1;
						SeedColorMask[Idx] = 1;

						const int32 x = Idx % Width;
						const int32 y = Idx / Width;
						for (int32 d = 0; d < 8; ++d)
						{
							const int32 nx = x + DX[d];
							const int32 ny = y + DY[d];
							if (nx >= 0 && nx < Width && ny >= 0 && ny < Height)
							{
								const int32 nIdx = ny * Width + nx;
								if (!ValidMask[nIdx] && !QueuedMask[nIdx])
								{
									QueuedMask[nIdx] = 1;
									NextFrontier.Add(nIdx);
								}
							}
						}
					}
					Swap(CurrentFrontier, NextFrontier);
				}

				if (MipIdx + 1 < NumMips)
				{
					PrevDilatedMipBytes.SetNumUninitialized(NumPixels * 4);
					FMemory::Memcpy(PrevDilatedMipBytes.GetData(), MipData, static_cast<SIZE_T>(NumPixels) * 4u);
					PrevDilatedW = Width;
					PrevDilatedH = Height;
				}
				Source.UnlockMip(MipIdx);
			}

			if (bBeganEdit)
			{
				Tex->PostEditChange();
				if (TotalDilated > 0)
				{
					Tex->MarkPackageDirty();
				}
			}
			return TotalDilated;
		}
#endif // WITH_EDITOR && WITH_EDITORONLY_DATA

#if WITH_EDITOR
		static UMaterialInstanceConstant* ResolveEditableSkinMic(UMaterialInterface* Mat)
		{
			return SeamDiffInternal::ResolveEditableSkinMic(Mat);
		}

		static void CollectEditableSkinMics(USkeletalMeshComponent* Comp, TArray<UMaterialInstanceConstant*>& OutMics)
		{
			if (!Comp) return;
			const int32 NumMats = Comp->GetNumMaterials();
			const TArray<FName> SlotNames = Comp->GetMaterialSlotNames();
			for (int32 m = 0; m < NumMats; ++m)
			{
				UMaterialInterface* Mat = Comp->GetMaterial(m);
				UMaterialInstanceConstant* Mic = ResolveEditableSkinMic(Mat);
				if (!Mic) continue;
				const FString SlotStr = SlotNames.IsValidIndex(m) ? SlotNames[m].ToString() : FString();
				if (!IsSkinMaterialSlotName(SlotStr) || !IsSkinMaterialSlotName(Mic->GetName())) continue;
				OutMics.AddUnique(Mic);
			}
			// Also scan the underlying SkeletalMesh asset material slots so every LOD skin MIC (LOD0/1/3/5-7) is covered
			if (USkeletalMesh* SkelMesh = Comp->GetSkeletalMeshAsset())
			{
				for (const FSkeletalMaterial& SM : SkelMesh->GetMaterials())
				{
					UMaterialInstanceConstant* Mic = ResolveEditableSkinMic(SM.MaterialInterface);
					if (!Mic) continue;
					if (!IsSkinMaterialSlotName(SM.MaterialSlotName.ToString()) || !IsSkinMaterialSlotName(Mic->GetName())) continue;
					OutMics.AddUnique(Mic);
				}
			}
		}
#endif // WITH_EDITOR

		static UMaterialInterface* FindPrimarySkinMaterial(USkeletalMeshComponent* Comp)
		{
			if (!Comp) return nullptr;
			const int32 NumMats = Comp->GetNumMaterials();
			const TArray<FName> SlotNames = Comp->GetMaterialSlotNames();
			UMaterialInterface* BestMat = nullptr;
			int32 BestScore = -1000;
			for (int32 i = 0; i < NumMats; ++i)
			{
				UMaterialInterface* Mat = Comp->GetMaterial(i);
				if (!Mat) continue;
				const FString SlotStr = SlotNames.IsValidIndex(i) ? SlotNames[i].ToString() : FString();
				const FString MatStr = Mat->GetName();
				const UMaterialInstanceDynamic* AsMid = Cast<UMaterialInstanceDynamic>(Mat);
				const FString ParentStr = (AsMid && AsMid->Parent) ? AsMid->Parent->GetName() : FString();
				int32 Score = 0;
				if (!IsSkinMaterialSlotName(SlotStr) || !IsSkinMaterialSlotName(MatStr) ||
					(!ParentStr.IsEmpty() && !IsSkinMaterialSlotName(ParentStr)))
				{
					Score -= 100;
				}
				const FString CombinedLower = (SlotStr + TEXT("_") + MatStr + TEXT("_") + ParentStr).ToLower();
				if (CombinedLower.Contains(TEXT("skin")) || CombinedLower.Contains(TEXT("head")) ||
					CombinedLower.Contains(TEXT("body")) || CombinedLower.Contains(TEXT("face")))
				{
					Score += 20;
				}
				if (CombinedLower.Contains(TEXT("lod0")) || CombinedLower.Contains(TEXT("lod1"))) Score += 5;
				if (Mat->GetSubsurfaceProfile_Internal() != nullptr) Score += 10;
				if (Score > BestScore)
				{
					BestScore = Score;
					BestMat = Mat;
				}
			}
			return BestMat;
		}
		static void InspectBakedSkinMaterialParams(
			UMaterialInterface* BodyMat,
			UMaterialInterface* FaceMat,
			float MaxAllowedMicroTilingRatio,
			FMetaHumanBakedTextureSeamReport& OutReport)
		{
			auto ReadSwitch = [](UMaterialInterface* Mat, const TCHAR* ParamName, bool& bFound, bool& bOutVal)
			{
				bFound = false;
				bOutVal = false;
				if (!Mat) return;
				FGuid ExprGuid;
				if (Mat->GetStaticSwitchParameterValue(FMaterialParameterInfo(FName(ParamName)), bOutVal, ExprGuid))
				{
					bFound = true;
				}
			};

			auto ReadTiling = [](UMaterialInterface* Mat) -> float
			{
				if (!Mat) return 0.0f;
				float Val = 0.0f;
				if (Mat->GetScalarParameterValue(FMaterialParameterInfo(FName(TEXT("Micro Skin Tiling"))), Val) && Val > 0.0f) return Val;
				if (Mat->GetScalarParameterValue(FMaterialParameterInfo(FName(TEXT("MicroNormalTiling"))), Val) && Val > 0.0f) return Val;
				return 0.0f;
			};

			ReadSwitch(FaceMat, TEXT("Use Bent Normal"), OutReport.bFoundHeadBentNormalSwitch, OutReport.bHeadUseBentNormal);
			ReadSwitch(BodyMat, TEXT("Use Bent Normal"), OutReport.bFoundBodyBentNormalSwitch, OutReport.bBodyUseBentNormal);
			ReadSwitch(FaceMat, TEXT("Use Material AO"), OutReport.bFoundHeadMaterialAOSwitch, OutReport.bHeadUseMaterialAO);
			ReadSwitch(BodyMat, TEXT("Use Material AO"), OutReport.bFoundBodyMaterialAOSwitch, OutReport.bBodyUseMaterialAO);

			if ((OutReport.bFoundHeadBentNormalSwitch && OutReport.bFoundBodyBentNormalSwitch && OutReport.bHeadUseBentNormal != OutReport.bBodyUseBentNormal) ||
				(OutReport.bFoundHeadMaterialAOSwitch && OutReport.bFoundBodyMaterialAOSwitch && OutReport.bHeadUseMaterialAO != OutReport.bBodyUseMaterialAO))
			{
				OutReport.bIndirectLightingSwitchMismatch = true;
				OutReport.FailureCodes.AddUnique(TEXT("METAHUMAN_HEAD_BODY_INDIRECT_AO_MISMATCH"));
			}

			OutReport.HeadMicroSkinTiling = ReadTiling(FaceMat);
			OutReport.BodyMicroSkinTiling = ReadTiling(BodyMat);
			if (OutReport.HeadMicroSkinTiling > 0.0f && OutReport.BodyMicroSkinTiling > 0.0f)
			{
				const float Ratio = FMath::Max(OutReport.HeadMicroSkinTiling, OutReport.BodyMicroSkinTiling) /
					FMath::Max(0.001f, FMath::Min(OutReport.HeadMicroSkinTiling, OutReport.BodyMicroSkinTiling));
				if (Ratio > MaxAllowedMicroTilingRatio)
				{
					OutReport.bMicroTilingMismatch = true;
					OutReport.FailureCodes.AddUnique(TEXT("METAHUMAN_HEAD_BODY_MICRO_TILING_MISMATCH"));
				}
			}
		}
	} // namespace BakedSkinSeamDetail

	FMetaHumanBakedTextureSeamReport AuditMetaHumanBakedTextureSeams(
		USkeletalMeshComponent* BodyComponent,
		USkeletalMeshComponent* FaceComponent,
		float MaxAllowedBlackGutterPercent,
		float MaxAllowedMicroTilingRatio)
	{
		FMetaHumanBakedTextureSeamReport Report;

		if (!BodyComponent && !FaceComponent)
		{
			Report.FailureCodes.AddUnique(TEXT("BAKED_SEAM_INVALID_COMPONENTS"));
			Report.SummaryLog = TEXT("[AgentDataOptics — BakedSkinSeams] FAIL: Both BodyComponent and FaceComponent are null.");
			return Report;
		}

		UMaterialInterface* BodyMat = BakedSkinSeamDetail::FindPrimarySkinMaterial(BodyComponent);
		UMaterialInterface* FaceMat = BakedSkinSeamDetail::FindPrimarySkinMaterial(FaceComponent);
		BakedSkinSeamDetail::InspectBakedSkinMaterialParams(BodyMat, FaceMat, MaxAllowedMicroTilingRatio, Report);

		TArray<BakedSkinSeamDetail::FCollectedSkinTexture> CollectedTextures;
		BakedSkinSeamDetail::CollectSkinTexturesForComponents(BodyComponent, FaceComponent, CollectedTextures);

		int32 InspectedTextureCount = 0;
		int32 UninspectedTextureCount = 0;
		for (const BakedSkinSeamDetail::FCollectedSkinTexture& Entry : CollectedTextures)
		{
			FMetaHumanBakedTextureSeamMetric Metric;
			Metric.ComponentName = Entry.FirstComponentName;
			Metric.MaterialName = Entry.FirstMaterialName;
			Metric.ParameterName = Entry.FirstParameterName;
			Metric.TexturePath = Entry.Texture->GetPathName();
			Metric.bVirtualTextured = Entry.Texture->VirtualTextureStreaming != 0;
			const bool bInspected = BakedSkinSeamDetail::InspectTextureBlackGutter(
				Entry.Texture, Entry.Users, Metric.Width, Metric.Height, Metric.BlackGutterPercent, Metric.BorderBlackAdjacentPixels);
			if (bInspected)
			{
				++InspectedTextureCount;
			}
			else
			{
				++UninspectedTextureCount;
				Metric.ParameterName += TEXT(" [UNINSPECTED_FORMAT]");
			}
			Metric.bNeedsDilation = bInspected && BakedSkinSeamDetail::DoesTextureNeedGutterDilation(
				Metric.Width, Metric.Height, Metric.BlackGutterPercent, Metric.BorderBlackAdjacentPixels, MaxAllowedBlackGutterPercent);

			if (Metric.BlackGutterPercent > Report.MaxBlackGutterPercent)
			{
				Report.MaxBlackGutterPercent = Metric.BlackGutterPercent;
			}
			if (Metric.bNeedsDilation)
			{
				++Report.UnpaddedTextureCount;
				Report.FailureCodes.AddUnique(TEXT("METAHUMAN_BAKED_UV_GUTTER_BLACK_BLEED"));
			}
			Report.TextureMetrics.Add(MoveTemp(Metric));
		}

		if (UninspectedTextureCount > 0 && InspectedTextureCount == 0)
		{
			Report.FailureCodes.AddUnique(TEXT("METAHUMAN_BAKED_SKIN_TEXTURES_UNINSPECTABLE"));
		}

		Report.bPassed = Report.FailureCodes.IsEmpty();
		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — BakedSkinSeams] %s | Inspected=%d Uninspected=%d UnpaddedTextures=%d (MaxBlackGutter=%.2f%%) | BentNormal(H=%d,B=%d) MatAO(H=%d,B=%d) | MicroTiling(H=%.1f,B=%.1f) | Failures=[%s]"),
			Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
			InspectedTextureCount,
			UninspectedTextureCount,
			Report.UnpaddedTextureCount,
			Report.MaxBlackGutterPercent,
			Report.bHeadUseBentNormal ? 1 : 0,
			Report.bBodyUseBentNormal ? 1 : 0,
			Report.bHeadUseMaterialAO ? 1 : 0,
			Report.bBodyUseMaterialAO ? 1 : 0,
			Report.HeadMicroSkinTiling,
			Report.BodyMicroSkinTiling,
			*FString::Join(Report.FailureCodes, TEXT(", ")));
		return Report;
	}

	FMetaHumanBakedTextureSeamFixReport AutoFixMetaHumanBakedTextureSeams(
		USkeletalMeshComponent* BodyComponent,
		USkeletalMeshComponent* FaceComponent,
		bool bDilateBakedSkinTextures,
		int32 MaxDilationPasses,
		bool bHarmonizeIndirectLightingSwitches,
		bool bHarmonizeMicroSkinTiling,
		bool bAlsoRunGeometrySeamWeld,
		bool bSaveModifiedAssets)
	{
		FMetaHumanBakedTextureSeamFixReport Report;
		if (!BodyComponent && !FaceComponent)
		{
			Report.SummaryLog = TEXT("[AgentDataOptics — BakedSkinSeamFix] FAIL: Both BodyComponent and FaceComponent are null.");
			return Report;
		}

		TArray<UObject*> ModifiedAssets;
#if WITH_EDITOR && WITH_EDITORONLY_DATA
		TArray<UTexture*> DilatedTextures;

		// 1. Dilate unpadded #000000 UV gutters on user-owned (/Game/) baked skin textures using the UNION UV0 mask of all users
		if (bDilateBakedSkinTextures)
		{
			TArray<BakedSkinSeamDetail::FCollectedSkinTexture> CollectedTextures;
			BakedSkinSeamDetail::CollectSkinTexturesForComponents(BodyComponent, FaceComponent, CollectedTextures);
			for (const BakedSkinSeamDetail::FCollectedSkinTexture& Entry : CollectedTextures)
			{
				const int32 DilatedPx = BakedSkinSeamDetail::DilateTexture2DUVGutters(Entry.Texture, Entry.Users, MaxDilationPasses);
				if (DilatedPx > 0)
				{
					++Report.DilatedTextureCount;
					Report.TotalDilatedPixels += DilatedPx;
					ModifiedAssets.AddUnique(Entry.Texture);
					DilatedTextures.AddUnique(Entry.Texture);
				}
			}
		}
#endif // WITH_EDITOR && WITH_EDITORONLY_DATA

		// 2. Harmonize Head & Body indirect lighting switches & Micro Skin Tiling across user-owned skin MICs
		UMaterialInterface* BodyMat = BakedSkinSeamDetail::FindPrimarySkinMaterial(BodyComponent);
		UMaterialInterface* FaceMat = BakedSkinSeamDetail::FindPrimarySkinMaterial(FaceComponent);

		if (BodyMat && FaceMat && (bHarmonizeIndirectLightingSwitches || bHarmonizeMicroSkinTiling))
		{
			FMetaHumanBakedTextureSeamReport PreAudit;
			// Match AuditMetaHumanBakedTextureSeams default threshold (1.20f) so every failing ratio in (1.20, 1.35] gets fixed!
			BakedSkinSeamDetail::InspectBakedSkinMaterialParams(BodyMat, FaceMat, 1.20f, PreAudit);

#if WITH_EDITOR
			// Align Head skin MICs' BentNormal/MaterialAO to Body (since Body lacks a BentNormal texture map).
			// Unwraps UMaterialInstanceDynamic wrappers (created by MetaHuman Face RigLogic) to their underlying
			// character-owned UMaterialInstanceConstant across all Face LOD slots (LOD0/1/3/5-7), only mutating
			// MICs that actually expose the switch parameter and have valid EditorOnlyData in an Editor/Commandlet session.
			if (bHarmonizeIndirectLightingSwitches && PreAudit.bIndirectLightingSwitchMismatch && FaceComponent && (GIsEditor || IsRunningCommandlet()))
			{
				TArray<UMaterialInstanceConstant*> FaceSkinMics;
				BakedSkinSeamDetail::CollectEditableSkinMics(FaceComponent, FaceSkinMics);
				for (UMaterialInstanceConstant* FaceMic : FaceSkinMics)
				{
					if (FaceMic->GetEditorOnlyData() == nullptr) continue;
					bool bChangedMic = false;
					if (PreAudit.bFoundHeadBentNormalSwitch && PreAudit.bFoundBodyBentNormalSwitch && PreAudit.bHeadUseBentNormal != PreAudit.bBodyUseBentNormal)
					{
						bool bCurVal = false;
						FGuid ExprGuid;
						if (FaceMic->GetStaticSwitchParameterValue(FMaterialParameterInfo(FName(TEXT("Use Bent Normal"))), bCurVal, ExprGuid) && bCurVal != PreAudit.bBodyUseBentNormal)
						{
							FaceMic->Modify();
							FaceMic->SetStaticSwitchParameterValueEditorOnly(FMaterialParameterInfo(FName(TEXT("Use Bent Normal"))), PreAudit.bBodyUseBentNormal);
							bChangedMic = true;
						}
					}
					if (PreAudit.bFoundHeadMaterialAOSwitch && PreAudit.bFoundBodyMaterialAOSwitch && PreAudit.bHeadUseMaterialAO != PreAudit.bBodyUseMaterialAO)
					{
						bool bCurVal = false;
						FGuid ExprGuid;
						if (FaceMic->GetStaticSwitchParameterValue(FMaterialParameterInfo(FName(TEXT("Use Material AO"))), bCurVal, ExprGuid) && bCurVal != PreAudit.bBodyUseMaterialAO)
						{
							FaceMic->Modify();
							FaceMic->SetStaticSwitchParameterValueEditorOnly(FMaterialParameterInfo(FName(TEXT("Use Material AO"))), PreAudit.bBodyUseMaterialAO);
							bChangedMic = true;
						}
					}
					if (bChangedMic)
					{
						FaceMic->UpdateStaticPermutation();
						FaceMic->PostEditChange();
						FaceMic->MarkPackageDirty();
						ModifiedAssets.AddUnique(FaceMic);
						Report.bHarmonizedIndirectSwitches = true;
					}
				}
			}
#endif // WITH_EDITOR

			// Align Body Micro Skin Tiling (or MicroNormalTiling) to Head Micro Skin Tiling (so pore scale matches across collar!)
			if (bHarmonizeMicroSkinTiling && PreAudit.bMicroTilingMismatch && PreAudit.HeadMicroSkinTiling > 0.0f && BodyComponent)
			{
				static const FName TilingParamNames[2] = { FName(TEXT("Micro Skin Tiling")), FName(TEXT("MicroNormalTiling")) };
#if WITH_EDITOR
				if (GIsEditor || IsRunningCommandlet())
				{
					TArray<UMaterialInstanceConstant*> BodySkinMics;
					BakedSkinSeamDetail::CollectEditableSkinMics(BodyComponent, BodySkinMics);
					for (UMaterialInstanceConstant* BodyMic : BodySkinMics)
					{
						if (BodyMic->GetEditorOnlyData() == nullptr) continue;
						bool bChangedMic = false;
						for (const FName& TilingParam : TilingParamNames)
						{
							float DummyVal = 0.0f;
							if (BodyMic->GetScalarParameterValue(FMaterialParameterInfo(TilingParam), DummyVal) &&
								!FMath::IsNearlyEqual(DummyVal, PreAudit.HeadMicroSkinTiling, 1.0e-3f))
							{
								BodyMic->Modify();
								BodyMic->SetScalarParameterValueEditorOnly(FMaterialParameterInfo(TilingParam), PreAudit.HeadMicroSkinTiling);
								bChangedMic = true;
							}
						}
						if (bChangedMic)
						{
							BodyMic->PostEditChange();
							BodyMic->MarkPackageDirty();
							ModifiedAssets.AddUnique(BodyMic);
							Report.bHarmonizedMicroSkinTiling = true;
						}
					}
				}
#endif // WITH_EDITOR
				// Also update any runtime UMaterialInstanceDynamic skin wrapper on BodyComponent so local MID overrides don't shadow the MIC fix
				const int32 NumBodyMats = BodyComponent->GetNumMaterials();
				const TArray<FName> BodySlotNames = BodyComponent->GetMaterialSlotNames();
				for (int32 m = 0; m < NumBodyMats; ++m)
				{
					if (UMaterialInstanceDynamic* BodyMid = Cast<UMaterialInstanceDynamic>(BodyComponent->GetMaterial(m)))
					{
						const FString SlotStr = BodySlotNames.IsValidIndex(m) ? BodySlotNames[m].ToString() : FString();
						const FString ParentName = BodyMid->Parent ? BodyMid->Parent->GetName() : FString();
						if (!BakedSkinSeamDetail::IsSkinMaterialSlotName(SlotStr) ||
							!BakedSkinSeamDetail::IsSkinMaterialSlotName(BodyMid->GetName()) ||
							(!ParentName.IsEmpty() && !BakedSkinSeamDetail::IsSkinMaterialSlotName(ParentName)))
						{
							continue;
						}
						for (const FName& TilingParam : TilingParamNames)
						{
							float DummyVal = 0.0f;
							if (BodyMid->GetScalarParameterValue(FMaterialParameterInfo(TilingParam), DummyVal))
							{
								BodyMid->SetScalarParameterValue(TilingParam, PreAudit.HeadMicroSkinTiling);
								Report.bHarmonizedMicroSkinTiling = true;
							}
						}
					}
				}
			}
		}

		// 3. Optional geometry/normal/contact-shadow seam weld pass
		if (bAlsoRunGeometrySeamWeld && BodyComponent && FaceComponent)
		{
			const FModularSeamFixReport GeomFix = AutoFixModularCharacterSeams(
				BodyComponent, FaceComponent, true, true, true, true, true, 25.0f, 2.5f, bSaveModifiedAssets);
			Report.bRanGeometrySeamWeld = GeomFix.bSuccess;
		}

#if WITH_EDITOR && WITH_EDITORONLY_DATA
		if (DilatedTextures.Num() > 0)
		{
			FTextureCompilingManager::Get().FinishCompilation(DilatedTextures);
		}
#endif
		TArray<FString> FailedSaveAssets;
		if (ModifiedAssets.Num() > 0)
		{
			if (BodyComponent) { BodyComponent->MarkRenderStateDirty(); }
			if (FaceComponent) { FaceComponent->MarkRenderStateDirty(); }
			FlushRenderingCommands();

#if WITH_EDITOR
			if (bSaveModifiedAssets)
			{
				for (UObject* Asset : ModifiedAssets)
				{
					if (SeamDiffInternal::CanSaveAssetToDisk(Asset) && !BakedSkinSeamDetail::SavePackageIfUserAsset(Asset))
					{
						FailedSaveAssets.AddUnique(Asset->GetName());
					}
				}
			}
#endif
		}

		const bool bDidAnyFix = (Report.DilatedTextureCount > 0 || Report.bHarmonizedIndirectSwitches ||
			Report.bHarmonizedMicroSkinTiling || Report.bRanGeometrySeamWeld);
		Report.bSuccess = bDidAnyFix && FailedSaveAssets.IsEmpty();
		const FString SaveFailSuffix = FailedSaveAssets.IsEmpty()
			? FString()
			: FString::Printf(TEXT(" | SAVE_FAILED=[%s]"), *FString::Join(FailedSaveAssets, TEXT(", ")));
		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — BakedSkinSeamFix] %s | DilatedTextures=%d (%d px) | HarmonizedIndirectAO=%s HarmonizedMicroTiling=%s GeomSeamWeld=%s%s"),
			Report.bSuccess ? TEXT("OK") : (FailedSaveAssets.IsEmpty() ? TEXT("NO_OP") : TEXT("SAVE_FAILED")),
			Report.DilatedTextureCount,
			Report.TotalDilatedPixels,
			Report.bHarmonizedIndirectSwitches ? TEXT("YES") : TEXT("NO"),
			Report.bHarmonizedMicroSkinTiling ? TEXT("YES") : TEXT("NO"),
			Report.bRanGeometrySeamWeld ? TEXT("YES") : TEXT("NO"),
			*SaveFailSuffix);
		return Report;
	}
}

#endif // ADO_WITH_SEAM_DIFF

// Copyright Solarian Industries LLC. MIT License.
// Pure-C++ Skeletal LOD Pose Parity & MetaHuman Breast/Pectoral LOD AutoFix implementation (ZERO UHT macros).

#include "ADO/ADO_LodPoseParity.h"

#if ADO_WITH_LOD_POSE_PARITY

#include "ADO/ADO_RhiGuards.h"
#include "ADO/ADO_SkinCache.h"
#include "Animation/AnimSequenceBase.h"
#include "BoneWeights.h"
#include "Components/LODSyncComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkeletalMeshLODSettings.h"
#include "GameFramework/Actor.h"
#include "MeshDescription.h"
#include "Misc/App.h"
#include "Misc/PackageName.h"
#include "RHI.h"
#include "Rendering/SkeletalMeshModel.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "RenderingThread.h"
#include "SkeletalMeshAttributes.h"
#include "StaticMeshAttributes.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "UObject/UnrealType.h"

namespace ADO_NS
{
	namespace LodParityDetail
	{
		static bool IsPectoralBoneName(const FName BoneName)
		{
			const FString Lower = BoneName.ToString().ToLower();
			return Lower.Contains(TEXT("clavicle_pec")) || Lower.Contains(TEXT("breast")) || Lower.Contains(TEXT("pec_"));
		}

		static bool IsEngineOrPluginTemplateAsset(const UObject* Asset)
		{
			if (!Asset) return true;
			const FString PkgName = Asset->GetOutermost()->GetName();
			return PkgName.StartsWith(TEXT("/Engine/")) || PkgName.StartsWith(TEXT("/MetaHumanCharacter/"));
		}

		static bool SaveAssetPackage(UObject* Asset)
		{
			if (!Asset) return false;
			UPackage* Pkg = Asset->GetOutermost();
			if (!Pkg || Pkg == GetTransientPackage() || IsEngineOrPluginTemplateAsset(Asset))
			{
				return false;
			}
			FString PackageFilename;
			if (!FPackageName::TryConvertLongPackageNameToFilename(Pkg->GetName(), PackageFilename, FPackageName::GetAssetPackageExtension()))
			{
				return false;
			}
			FSavePackageArgs SaveArgs;
			SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
			return UPackage::SavePackage(Pkg, Asset, *PackageFilename, SaveArgs);
		}

		static int32 CountBoneWeightedVerticesInLod(USkeletalMesh* SkelMesh, int32 LodIdx, int32 BoneIndex)
		{
			if (!SkelMesh || BoneIndex == INDEX_NONE) return 0;

			// Prefer MeshDescription when available (reflects latest committed edits immediately).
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

			// Fallback to compiled render data sections when MeshDescription is stripped.
			const FSkeletalMeshRenderData* RenderData = SkelMesh->GetResourceForRendering();
			if (RenderData && RenderData->LODRenderData.IsValidIndex(LodIdx))
			{
				const FSkeletalMeshLODRenderData& LodData = RenderData->LODRenderData[LodIdx];
				int32 Count = 0;
				const FSkinWeightVertexBuffer& SWVB = LodData.SkinWeightVertexBuffer;
				const uint32 NumVerts = SWVB.GetNumVertices();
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
					const uint32 MaxInf = SWVB.GetMaxBoneInfluences();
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

			return 0;
		}

		static bool IsBoneListedInBonesToRemove(const USkeletalMesh* SkelMesh, int32 LodIdx, FName BoneName)
		{
			if (!SkelMesh) return false;
			const FSkeletalMeshLODInfo* LodInfo = SkelMesh->GetLODInfo(LodIdx);
			if (LodInfo)
			{
				for (const FBoneReference& Ref : LodInfo->BonesToRemove)
				{
					if (Ref.BoneName == BoneName)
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

		// Save original component state so audit is 100% read-only and non-destructive
		const int32 OrigForcedLod = TargetComponent->GetForcedLOD();
		const bool bOrigOverrideMinLod = TargetComponent->bOverrideMinLod;
		const int32 OrigMinLodModel = TargetComponent->MinLodModel;
		const EAnimationMode::Type OrigAnimMode = TargetComponent->GetAnimationMode();
		UAnimationAsset* OrigAnimAsset = TargetComponent->AnimationData.AnimToPlay;
		const bool bOrigPlaying = TargetComponent->AnimationData.bSavedPlaying;
		const float OrigPosition = TargetComponent->AnimationData.SavedPosition;
		const bool bOrigLooping = TargetComponent->AnimationData.bSavedLooping;
		const EVisibilityBasedAnimTickOption OrigVisTick = TargetComponent->VisibilityBasedAnimTickOption;
		const bool bOrigUpdateAnimInEditor = TargetComponent->GetUpdateAnimationInEditor();
		const bool bOrigDisablePostProcess = TargetComponent->GetDisablePostProcessBlueprint();

		TargetComponent->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
		TargetComponent->SetUpdateAnimationInEditor(true);
		TargetComponent->SetDisablePostProcessBlueprint(false);

		auto EvaluateAtLod = [&](int32 LodIdx)
		{
			TargetComponent->SetForcedLOD(LodIdx + 1);
			TargetComponent->bOverrideMinLod = true;
			TargetComponent->MinLodModel = LodIdx;
			TargetComponent->SetPredictedLODLevel(LodIdx);
			TargetComponent->RecalcRequiredBones(LodIdx);
			if (OptionalAnimationAsset)
			{
				TargetComponent->OverrideAnimationData(OptionalAnimationAsset, /*bIsLooping=*/false, /*bIsPlaying=*/false, SampleTimeSec, 0.0f);
			}
			// Visibility pulse + TickPose forces SkinnedMeshComponent & PostProcessAnimInstance (RigLogic)
			// to re-evaluate RequiredBones and DNA variable joints at this exact LodIdx (instead of caching LOD 0)!
			if (TargetComponent->IsRegistered())
			{
				const bool bWasVis = TargetComponent->IsVisible();
				TargetComponent->SetVisibility(false, false);
				TargetComponent->SetVisibility(bWasVis, false);
			}
			TargetComponent->TickPose(0.016f, /*bNeedsValidRootMotion=*/false);
			TargetComponent->RefreshBoneTransforms();
			TargetComponent->TickPose(0.016f, /*bNeedsValidRootMotion=*/false);
			TargetComponent->RefreshBoneTransforms();
		};

		// Warm up LOD 0 first so LOD 0 isn't stale from any prior frame
		EvaluateAtLod(0);

		TMap<FName, FVector> Lod0RelPosCm;
		TMap<FName, int32> Lod0WeightCounts;

		for (int32 LodIdx = 0; LodIdx < Report.NumLods; ++LodIdx)
		{
			EvaluateAtLod(LodIdx);

			const FVector RefPos = (ResolvedRefBone != NAME_None)
				? TargetComponent->GetSocketTransform(ResolvedRefBone, RTS_Component).GetLocation()
				: FVector::ZeroVector;

			const TArray<FBoneIndexType>& RequiredBones = TargetComponent->RequiredBones;

			for (const FName& BoneName : AuditBones)
			{
				const int32 BoneIdx = RefSkel.FindBoneIndex(BoneName);
				FLodBoneDriftSample Sample;
				Sample.LodIndex = LodIdx;
				Sample.BoneName = BoneName.ToString();
				Sample.bListedInBonesToRemove = LodParityDetail::IsBoneListedInBonesToRemove(SkelMesh, LodIdx, BoneName);
				Sample.WeightedVertexCountInLod = LodParityDetail::CountBoneWeightedVerticesInLod(SkelMesh, LodIdx, BoneIdx);

				const FVector BonePos = TargetComponent->GetSocketTransform(BoneName, RTS_Component).GetLocation();
				const bool bInRequired = (BoneIdx != INDEX_NONE) && (RequiredBones.IsEmpty() || RequiredBones.Contains(static_cast<FBoneIndexType>(BoneIdx)));
				const bool bZeroOriginCollapsed = BonePos.IsNearlyZero(1.0e-3) && !RefPos.IsNearlyZero(1.0e-2);
				Sample.bBonePresentInLod = bInRequired && !bZeroOriginCollapsed && !Sample.bListedInBonesToRemove;
				Sample.RelativePosToRefBoneCm = BonePos - RefPos;

				if (LodIdx == 0)
				{
					Lod0RelPosCm.Add(BoneName, Sample.RelativePosToRefBoneCm);
					Lod0WeightCounts.Add(BoneName, Sample.WeightedVertexCountInLod);
				}
				else
				{
					const FVector BaseRel = Lod0RelPosCm.FindRef(BoneName);
					const int32 Lod0Weights = Lod0WeightCounts.FindRef(BoneName);

					if (!Sample.bBonePresentInLod)
					{
						Report.StrippedBoneNames.AddUnique(FString::Printf(TEXT("%s@LOD%d"), *Sample.BoneName, LodIdx));
						Report.FailureCodes.AddUnique(TEXT("SKELETAL_LOD_BONE_STRIPPED"));
						if (LodParityDetail::IsPectoralBoneName(BoneName))
						{
							Report.FailureCodes.AddUnique(TEXT("METAHUMAN_BREAST_LOD_WEIGHTS_DROPPED"));
						}
					}
					else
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

		// Optional 4-panel diagnostic strip on the worst drifting LOD around the pectoral/worst bone!
		if (!OptionalDiagnosticStripPngPath.IsEmpty() && Report.bUsedHardwareRhi)
		{
			const int32 CaptureLod = (Report.WorstLodIndex > 0) ? Report.WorstLodIndex : FMath::Min(2, Report.NumLods - 1);
			EvaluateAtLod(CaptureLod);
			const FName FocusBone = !Report.WorstBoneName.IsEmpty() ? FName(*Report.WorstBoneName) : (AuditBones.Num() > 0 ? AuditBones[0] : ResolvedRefBone);
			const FVector FocusWorld = (FocusBone != NAME_None)
				? TargetComponent->GetSocketLocation(FocusBone)
				: TargetComponent->Bounds.Origin;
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

		// Restore original component state cleanly
		TargetComponent->SetForcedLOD(OrigForcedLod);
		TargetComponent->bOverrideMinLod = bOrigOverrideMinLod;
		TargetComponent->MinLodModel = OrigMinLodModel;
		TargetComponent->SetPredictedLODLevel(FMath::Max(0, OrigForcedLod - 1));
		TargetComponent->VisibilityBasedAnimTickOption = OrigVisTick;
		TargetComponent->SetUpdateAnimationInEditor(bOrigUpdateAnimInEditor);
		TargetComponent->SetDisablePostProcessBlueprint(bOrigDisablePostProcess);
		if (OptionalAnimationAsset)
		{
			if (OrigAnimMode == EAnimationMode::AnimationSingleNode && OrigAnimAsset)
			{
				TargetComponent->OverrideAnimationData(OrigAnimAsset, bOrigLooping, bOrigPlaying, OrigPosition, 1.0f);
			}
			else if (OrigAnimMode != EAnimationMode::AnimationSingleNode)
			{
				TargetComponent->SetAnimationMode(OrigAnimMode);
			}
		}
		TargetComponent->RecalcRequiredBones(FMath::Max(0, OrigForcedLod - 1));
		TargetComponent->RefreshBoneTransforms();

		Report.bPassed = Report.FailureCodes.IsEmpty();
		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — LodPoseParity] %s (%s) | LODs=%d RefBone=%s | MaxDrift=%.2fmm (Vertical=%.2fmm) Worst=%s@LOD%d | Stripped=%d WeightDropped=%d | Failures=[%s]"),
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

		static const FName ProtectedBones[] = {
			FName(TEXT("clavicle_pec_l")),
			FName(TEXT("clavicle_pec_r")),
			FName(TEXT("spine_04_latissimus_l")),
			FName(TEXT("spine_04_latissimus_r"))
		};

		TSet<int32> PectoralBoneIndices;
		for (const FName& B : ProtectedBones)
		{
			const int32 Idx = RefSkel.FindBoneIndex(B);
			if (Idx != INDEX_NONE)
			{
				PectoralBoneIndices.Add(Idx);
			}
		}

		bool bModifiedMesh = false;
		USkeletalMeshLODSettings* NewLocalLodSettings = nullptr;

		// 1. Remove pectoral / latissimus corrective bones from BonesToRemove across LOD 1..N-1 on a clean local LODSettings.
		//    NOTE: USkeletalMesh::SetLODSettings() overwrites LODInfo->BonesToRemove from LODSettings->BoneList, AND
		//    UE 5.9's SetLODSettingsFromMesh() appends to Setting.BoneList without resetting it — so we MUST strip
		//    LODInfo->BonesToRemove first, populate a FRESH NewObject<USkeletalMeshLODSettings> via SetLODSettingsFromMesh,
		//    and then assign it with SkelMesh->SetLODSettings()!
		if (bRestorePectoralBonesInLodSettings)
		{
			SkelMesh->Modify();
			bool bAnyProtectedRemovedInSettings = false;
			for (int32 LodIdx = 1; LodIdx < NumLods; ++LodIdx)
			{
				for (const FName& Protected : ProtectedBones)
				{
					if (LodParityDetail::IsBoneListedInBonesToRemove(SkelMesh, LodIdx, Protected))
					{
						bAnyProtectedRemovedInSettings = true;
						break;
					}
				}
				if (FSkeletalMeshLODInfo* LodInfo = SkelMesh->GetLODInfo(LodIdx))
				{
					const int32 Removed = LodInfo->BonesToRemove.RemoveAll([&](const FBoneReference& Ref)
					{
						for (const FName& Protected : ProtectedBones)
						{
							if (Ref.BoneName == Protected) return true;
						}
						return false;
					});
					if (Removed > 0)
					{
						Report.RestoredBonesInLodInfoCount += Removed;
						bModifiedMesh = true;
					}
				}
			}

			// Never mutate shared /MetaHumanCharacter/ or /Engine/ LODSettings templates; construct a fresh local
			// USkeletalMeshLODSettings in the mesh's package from the cleaned LODInfo array!
			if (USkeletalMeshLODSettings* ExistingLodSettings = SkelMesh->GetLODSettings())
			{
				if (bAnyProtectedRemovedInSettings || Report.RestoredBonesInLodInfoCount > 0)
				{
					UPackage* OuterPkg = SkelMesh->GetOutermost();
					const FName LocalName = MakeUniqueObjectName(OuterPkg, USkeletalMeshLODSettings::StaticClass(), FName(*(SkelMesh->GetName() + TEXT("_LODSettings_ADOPecParity"))));
					USkeletalMeshLODSettings* FreshSettings = NewObject<USkeletalMeshLODSettings>(OuterPkg, LocalName, RF_Public | RF_Standalone);
					if (FreshSettings)
					{
						FreshSettings->Modify();
						FreshSettings->SetLODSettingsFromMesh(SkelMesh);
						SkelMesh->SetLODSettings(FreshSettings);
						NewLocalLodSettings = FreshSettings;
						Report.bClonedLocalLodSettings = true;
						bModifiedMesh = true;
					}
				}
			}
		}

		// 2. Transfer LOD 0 pectoral skin weights onto LOD 2..N-1 FMeshDescription vertices
		if (bTransferLod0PectoralSkinWeights && !PectoralBoneIndices.IsEmpty() && SkelMesh->HasMeshDescription(0))
		{
			const FMeshDescription* Lod0MD = SkelMesh->GetMeshDescription(0);
			if (Lod0MD)
			{
				FStaticMeshConstAttributes Lod0StaticAttrs(*Lod0MD);
				FSkeletalMeshConstAttributes Lod0SkelAttrs(*Lod0MD);
				TVertexAttributesConstRef<FVector3f> Lod0Pos = Lod0StaticAttrs.GetVertexPositions();
				FSkinWeightsVertexAttributesConstRef Lod0VSW = Lod0SkelAttrs.GetVertexSkinWeights();

				struct FPecSourceVert
				{
					FVector Pos;
					UE::AnimationCore::FBoneWeights Weights;
				};
				TArray<FPecSourceVert> PecSources;
				FBox PecBounds(ForceInit);

				if (Lod0Pos.IsValid() && Lod0VSW.IsValid())
				{
					for (const FVertexID VID : Lod0MD->Vertices().GetElementIDs())
					{
						TArray<UE::AnimationCore::FBoneWeight> CopiedWeights;
						bool bHasPec = false;
						for (const UE::AnimationCore::FBoneWeight& BW : Lod0VSW.Get(VID))
						{
							if (BW.GetWeight() > 0.0f)
							{
								CopiedWeights.Add(BW);
							}
							if (PectoralBoneIndices.Contains(BW.GetBoneIndex()) && BW.GetWeight() > 0.01f)
							{
								bHasPec = true;
							}
						}
						if (bHasPec && CopiedWeights.Num() > 0)
						{
							const FVector P(Lod0Pos[VID]);
							PecSources.Add({ P, UE::AnimationCore::FBoneWeights::Create(CopiedWeights) });
							PecBounds += P;
						}
					}
				}

				if (PecSources.Num() > 0)
				{
					const double MaxDistSq = FMath::Square(static_cast<double>(FMath::Max(0.25f, MaxSkinWeightTransferRadiusCm)));
					PecBounds = PecBounds.ExpandBy(static_cast<double>(MaxSkinWeightTransferRadiusCm) + 0.5);

					for (int32 LodIdx = 2; LodIdx < NumLods; ++LodIdx)
					{
						if (!SkelMesh->HasMeshDescription(LodIdx)) continue;
						FMeshDescription* LodMD = SkelMesh->GetMeshDescription(LodIdx);
						if (!LodMD) continue;

						FStaticMeshConstAttributes LodStaticAttrs(*LodMD);
						FSkeletalMeshAttributes LodSkelAttrs(*LodMD);
						TVertexAttributesConstRef<FVector3f> LodPos = LodStaticAttrs.GetVertexPositions();
						FSkinWeightsVertexAttributesRef LodVSW = LodSkelAttrs.GetVertexSkinWeights();
						if (!LodPos.IsValid() || !LodVSW.IsValid()) continue;

						int32 UpdatedThisLod = 0;
						for (const FVertexID VID : LodMD->Vertices().GetElementIDs())
						{
							const FVector P(LodPos[VID]);
							if (!PecBounds.IsInsideOrOn(P)) continue;

							// Skip if vertex already carries non-zero pectoral weight
							bool bAlreadyHasPec = false;
							for (const UE::AnimationCore::FBoneWeight& BW : LodVSW.Get(VID))
							{
								if (PectoralBoneIndices.Contains(BW.GetBoneIndex()) && BW.GetWeight() > 0.01f)
								{
									bAlreadyHasPec = true;
									break;
								}
							}
							if (bAlreadyHasPec) continue;

							double BestD2 = MaxDistSq;
							int32 BestSrcIdx = INDEX_NONE;
							for (int32 s = 0; s < PecSources.Num(); ++s)
							{
								const double D2 = FVector::DistSquared(P, PecSources[s].Pos);
								if (D2 <= BestD2)
								{
									BestD2 = D2;
									BestSrcIdx = s;
								}
							}
							if (BestSrcIdx != INDEX_NONE)
							{
								LodVSW.Set(VID, PecSources[BestSrcIdx].Weights);
								++UpdatedThisLod;
							}
						}

						if (UpdatedThisLod > 0)
						{
							SkelMesh->Modify();
							SkelMesh->CommitMeshDescription(LodIdx);
							++Report.TransferredSkinWeightLodCount;
							Report.TransferredSkinWeightVertexCount += UpdatedThisLod;
							bModifiedMesh = true;
						}
					}
				}
			}
		}

		// 3. Stock-UE-5.9 RigLogic LOD2+ drop guard:
		//    Patch ULODSyncComponent on Owner so global LOD 0..7 maps Body to 0..1 (clamping existing entries OR
		//    inserting a new "Body" entry when absent — stock UE 5.9 MetaHumans omit "Body" from CustomLODMapping!),
		//    preventing stock UE 5.9 FAnimNode_RigLogic from dropping clavicle_pec_l/r at Body LOD >= 2!
		if (bClampStockRigLogicLodSyncToLod1)
		{
			bool bFoundLodSync = false;
			if (AActor* Owner = TargetComponent->GetOwner())
			{
				TArray<ULODSyncComponent*> LodSyncComps;
				Owner->GetComponents<ULODSyncComponent>(LodSyncComps);
				for (ULODSyncComponent* LodSync : LodSyncComps)
				{
					if (!LodSync) continue;
					bFoundLodSync = true;

					// Resolve the component sync key used by LODSync ("Body" if listed in ComponentsToSync, else TargetComponent name)
					FName BodySyncKey = TargetComponent->GetFName();
					for (const FComponentSync& CS : LodSync->ComponentsToSync)
					{
						if (CS.Name.ToString().Equals(TEXT("Body"), ESearchCase::IgnoreCase) || CS.Name == TargetComponent->GetFName())
						{
							BodySyncKey = CS.Name;
							break;
						}
					}

					LodSync->Modify();
					FLODMappingData* ExistingMapping = LodSync->CustomLODMapping.Find(BodySyncKey);
					if (ExistingMapping && ExistingMapping->Mapping.Num() > 0)
					{
						for (int32& Elem : ExistingMapping->Mapping)
						{
							if (Elem > 1)
							{
								Elem = 1;
								Report.bPatchedLodSyncMapping = true;
							}
						}
					}
					else
					{
						FLODMappingData NewData;
						const int32 TotalGlobalLods = (LodSync->NumLODs > 0) ? LodSync->NumLODs : FMath::Max(8, NumLods * 2);
						NewData.Mapping.SetNum(TotalGlobalLods);
						for (int32 k = 0; k < TotalGlobalLods; ++k)
						{
							// 2:1 Face:Body pairing clamped cleanly to Body LOD <= 1 ([0,0,1,1,1,1,1,1])
							NewData.Mapping[k] = FMath::Min(1, k / 2);
						}
						LodSync->CustomLODMapping.Add(BodySyncKey, MoveTemp(NewData));
						Report.bPatchedLodSyncMapping = true;
					}
					if (Report.bPatchedLodSyncMapping)
					{
						LodSync->MarkPackageDirty();
					}
				}
			}

			// For standalone body meshes without a LODSyncComponent, tighten LOD 2+ ScreenSize so normal camera
			// distances stay on LOD 0..1 (where stock UE 5.9 RigLogic still drives clavicle_pec_l/r).
			if (!bFoundLodSync)
			{
				for (int32 LodIdx = 2; LodIdx < NumLods; ++LodIdx)
				{
					if (FSkeletalMeshLODInfo* LodInfo = SkelMesh->GetLODInfo(LodIdx))
					{
						if (LodInfo->ScreenSize.Default > 0.005f)
						{
							SkelMesh->Modify();
							LodInfo->ScreenSize.Default = 0.002f / static_cast<float>(LodIdx);
							Report.bClampedHigherLodScreenSizes = true;
							bModifiedMesh = true;
						}
					}
				}
			}
		}

		if (bModifiedMesh)
		{
			SkelMesh->PostEditChange();
			SkelMesh->MarkPackageDirty();
			TargetComponent->MarkRenderStateDirty();
			if (TargetComponent->IsRegistered())
			{
				TargetComponent->RecreateRenderState_Concurrent();
			}
			TargetComponent->RefreshBoneTransforms();
			FlushRenderingCommands();

			if (bSaveModifiedAssets)
			{
				LodParityDetail::SaveAssetPackage(SkelMesh);
				if (NewLocalLodSettings)
				{
					LodParityDetail::SaveAssetPackage(NewLocalLodSettings);
				}
			}
		}

		Report.bSuccess = (Report.RestoredBonesInLodInfoCount > 0 || Report.bClonedLocalLodSettings ||
			Report.TransferredSkinWeightVertexCount > 0 || Report.bPatchedLodSyncMapping || Report.bClampedHigherLodScreenSizes);
		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — BreastLodFix] %s (%s) | ClonedLODSettings=%s RestoredBones=%d TransferredWeightLODs=%d (%d verts) | PatchedLODSync=%s ClampedScreenSize=%s | StockRigLogicMaxLOD=%d"),
			*SkelMesh->GetName(),
			Report.bSuccess ? TEXT("OK") : TEXT("NO_OP"),
			Report.bClonedLocalLodSettings ? TEXT("YES") : TEXT("NO"),
			Report.RestoredBonesInLodInfoCount,
			Report.TransferredSkinWeightLodCount,
			Report.TransferredSkinWeightVertexCount,
			Report.bPatchedLodSyncMapping ? TEXT("YES") : TEXT("NO"),
			Report.bClampedHigherLodScreenSizes ? TEXT("YES") : TEXT("NO"),
			Report.RecommendedMaxStockRigLogicLod);
		return Report;
	}
}

#endif // ADO_WITH_LOD_POSE_PARITY

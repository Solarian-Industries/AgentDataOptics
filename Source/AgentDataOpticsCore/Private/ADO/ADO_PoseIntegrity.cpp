// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ Skeletal Pose Integrity, MetaHuman Whole-Rig Head/Body Drift, UAF Editor Pose,
// and Bone Stretch Metrology + Stock-UE-5.9 AutoFix implementation (ZERO UHT macros, ZERO extra plugin deps).

#include "ADO/ADO_PoseIntegrity.h"

#if ADO_WITH_POSE_INTEGRITY

#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"
#include "ADO/ADO_SkinCache.h"

#include "Animation/AnimClassInterface.h"
#include "Animation/AnimInstance.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Engine/AssetUserData.h"
#include "Engine/EngineTypes.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkinnedAsset.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Character.h"
#include "Misc/App.h"
#include "Misc/Paths.h"
#include "RHI.h"
#include "ReferenceSkeleton.h"
#include "StructUtils/InstancedStruct.h"
#include "StructUtils/PropertyBag.h"
#include "UObject/Package.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/TextProperty.h"
#include "UObject/UnrealType.h"

namespace ADO_NS
{
	namespace PoseIntegrityDetail
	{
		// Zero-data-member accessor to read USkinnedMeshComponent's protected bHasValidBoneTransform bitfield.
		struct FSkinnedMeshProtectedAccessor : public USkinnedMeshComponent
		{
			static bool ReadOwnHasValidBoneTransform(const USkinnedMeshComponent* Comp)
			{
				if (!Comp) return false;
				return static_cast<const FSkinnedMeshProtectedAccessor*>(Comp)->bHasValidBoneTransform != 0;
			}

			static bool ReadHasValidBoneTransform(const USkinnedMeshComponent* Comp)
			{
				if (!Comp) return false;
				const USkinnedMeshComponent* Cur = Comp;
				int32 Guard = 0;
				while (Cur && Cur->LeaderPoseComponent.IsValid() && Guard++ < 8)
				{
					const USkinnedMeshComponent* Leader = Cur->LeaderPoseComponent.Get();
					if (!Leader || Leader == Cur) break;
					Cur = Leader;
				}
				return ReadOwnHasValidBoneTransform(Cur);
			}

			static void MarkNeedFlipAndFinalize(USkinnedMeshComponent* Comp)
			{
				if (!Comp) return;
				FSkinnedMeshProtectedAccessor* Acc = static_cast<FSkinnedMeshProtectedAccessor*>(Comp);
				Acc->bNeedToFlipSpaceBaseBuffers = true;
				// Clear bHasValidBoneTransform before FinalizeBoneTransform() so FlipEditableSpaceBases()
				// synchronizes BOTH double-buffered SpaceBases slots (matching ApplyEditedComponentSpaceTransforms).
				Acc->bHasValidBoneTransform = false;
				Comp->FinalizeBoneTransform();
			}

			static void MarkAllValidMeshPoseTransforms(USkinnedMeshComponent* Comp, int32 NumBones)
			{
				if (!Comp || NumBones <= 0) return;
				FSkinnedMeshProtectedAccessor* Acc = static_cast<FSkinnedMeshProtectedAccessor*>(Comp);
				Acc->GetMutableValidMeshPoseTransforms().Init(true, NumBones);
				Acc->bValidMeshPoseTransformsUpToDate = true;
			}
		};

		static void ComputeRefSkeletonComponentSpace(const FReferenceSkeleton& RefSkel, TArray<FTransform>& OutCS)
		{
			const int32 NumBones = RefSkel.GetNum();
			OutCS.SetNum(NumBones);
			const TArray<FTransform>& LocalPoses = RefSkel.GetRefBonePose();
			for (int32 i = 0; i < NumBones; ++i)
			{
				const int32 ParentIdx = RefSkel.GetParentIndex(i);
				const FTransform Local = LocalPoses.IsValidIndex(i) ? LocalPoses[i] : FTransform::Identity;
				if (ParentIdx != INDEX_NONE && ParentIdx < i && OutCS.IsValidIndex(ParentIdx))
				{
					OutCS[i] = Local * OutCS[ParentIdx];
				}
				else
				{
					OutCS[i] = Local;
				}
			}
		}

		static bool ResolveComponentSpaceTransforms(const USkinnedMeshComponent* Comp, TArray<FTransform>& OutCS, TBitArray<>& OutEvaluatedMask, int32 Depth = 0)
		{
			OutCS.Reset();
			OutEvaluatedMask.Empty();
			if (!Comp || Depth > 8) return false;

			if (const USkinnedMeshComponent* Leader = Comp->LeaderPoseComponent.Get())
			{
				if (Leader != Comp)
				{
					const USkinnedAsset* FollowerAsset = Comp->GetSkinnedAsset();
					if (!FollowerAsset) return false;

					TArray<FTransform> LeaderCS;
					TBitArray<> LeaderMask;
					if (!ResolveComponentSpaceTransforms(Leader, LeaderCS, LeaderMask, Depth + 1))
					{
						return false;
					}

					const FReferenceSkeleton& FollowerRef = FollowerAsset->GetRefSkeleton();
					const int32 NumFollowerBones = FollowerRef.GetNum();
					if (NumFollowerBones <= 0) return false;

					const TArray<int32>& LeaderBoneMap = Comp->GetLeaderBoneMap();
					const USkinnedAsset* LeaderAsset = Leader->GetSkinnedAsset();
					const FReferenceSkeleton* LeaderRefPtr = LeaderAsset ? &LeaderAsset->GetRefSkeleton() : nullptr;
					const TArray<FTransform>& FollowerRefLocal = FollowerRef.GetRefBonePose();

					OutCS.SetNum(NumFollowerBones);
					OutEvaluatedMask.Init(true, NumFollowerBones);
					for (int32 i = 0; i < NumFollowerBones; ++i)
					{
						int32 LeaderBoneIdx = INDEX_NONE;
						if (LeaderBoneMap.IsValidIndex(i))
						{
							LeaderBoneIdx = LeaderBoneMap[i];
						}
						else if (LeaderBoneMap.IsEmpty() && LeaderRefPtr)
						{
							LeaderBoneIdx = LeaderRefPtr->FindBoneIndex(FollowerRef.GetBoneName(i));
						}

						if (LeaderBoneIdx != INDEX_NONE && LeaderCS.IsValidIndex(LeaderBoneIdx))
						{
							OutCS[i] = LeaderCS[LeaderBoneIdx];
							OutEvaluatedMask[i] = LeaderMask.IsValidIndex(LeaderBoneIdx) ? LeaderMask[LeaderBoneIdx] : true;
						}
						else
						{
							const int32 ParentIdx = FollowerRef.GetParentIndex(i);
							const FTransform Local = FollowerRefLocal.IsValidIndex(i) ? FollowerRefLocal[i] : FTransform::Identity;
							if (ParentIdx != INDEX_NONE && ParentIdx < i && OutCS.IsValidIndex(ParentIdx))
							{
								OutCS[i] = Local * OutCS[ParentIdx];
								OutEvaluatedMask[i] = OutEvaluatedMask[ParentIdx];
							}
							else
							{
								OutCS[i] = Local;
								OutEvaluatedMask[i] = true;
							}
						}
					}
					return true;
				}
			}

			OutCS = Comp->GetComponentSpaceTransforms();
			if (OutCS.IsEmpty()) return false;

			// Track which bone indices were actually evaluated at the active LOD (UE 5.9 leaves unevaluated
			// LOD/unweighted bones at FTransform::Identity (0,0,0) in ComponentSpaceTransformsArray).
			const TBitArray<>& ValidBits = Comp->GetValidMeshPoseTransforms();
			if (ValidBits.Num() == OutCS.Num() && ValidBits.Find(true) != INDEX_NONE)
			{
				OutEvaluatedMask = ValidBits;
			}
			else if (const USkeletalMeshComponent* SkelComp = Cast<USkeletalMeshComponent>(Comp);
				SkelComp && !SkelComp->FillComponentSpaceTransformsRequiredBones.IsEmpty())
			{
				OutEvaluatedMask.Init(false, OutCS.Num());
				for (const FBoneIndexType ReqIdx : SkelComp->FillComponentSpaceTransformsRequiredBones)
				{
					if (OutEvaluatedMask.IsValidIndex(ReqIdx))
					{
						OutEvaluatedMask[ReqIdx] = true;
					}
				}
			}
			else
			{
				OutEvaluatedMask.Init(true, OutCS.Num());
			}
			return true;
		}

		static bool ResolveComponentSpaceTransforms(const USkinnedMeshComponent* Comp, TArray<FTransform>& OutCS, int32 Depth = 0)
		{
			TBitArray<> UnusedMask;
			return ResolveComponentSpaceTransforms(Comp, OutCS, UnusedMask, Depth);
		}

		static bool HasNonZeroBoneTranslation(const TArray<FTransform>& Transforms)
		{
			for (const FTransform& T : Transforms)
			{
				if (!T.GetLocation().IsNearlyZero(1.0e-3))
				{
					return true;
				}
			}
			return false;
		}

		static bool IsFiniteTransform(const FTransform& T)
		{
			const FVector Loc = T.GetLocation();
			const FQuat Rot = T.GetRotation();
			const FVector Scl = T.GetScale3D();
			return !Loc.ContainsNaN() && !Rot.ContainsNaN() && !Scl.ContainsNaN() &&
				FMath::IsFinite(Loc.X) && FMath::IsFinite(Loc.Y) && FMath::IsFinite(Loc.Z) &&
				FMath::IsFinite(Rot.X) && FMath::IsFinite(Rot.Y) && FMath::IsFinite(Rot.Z) && FMath::IsFinite(Rot.W);
		}

		static float QuatAngularDistanceDeg(const FQuat& A, const FQuat& B)
		{
			if (A.ContainsNaN() || B.ContainsNaN()) return 180.0f;
			const FQuat NA = A.GetNormalized();
			const FQuat NB = B.GetNormalized();
			const double Rad = NA.AngularDistance(NB);
			return FMath::IsFinite(Rad) ? static_cast<float>(FMath::RadiansToDegrees(Rad)) : 180.0f;
		}

		static void InspectAnimClassForCopyPoseAndRigLogic(
			UClass* AnimClass,
			UAnimInstance* OptionalInstance,
			const USkeletalMeshComponent* BodyComponent,
			bool bFaceAttachedToBody,
			bool& bOutHasCopyPoseNode,
			bool& bOutCopyPoseTargetsBody,
			bool& bOutHasRigLogicNode)
		{
			if (!AnimClass) return;
			const IAnimClassInterface* AnimIface = IAnimClassInterface::GetFromClass(AnimClass);
			if (!AnimIface) return;

			const UObject* ContainerObj = (OptionalInstance && OptionalInstance->IsA(AnimClass))
				? static_cast<const UObject*>(OptionalInstance)
				: static_cast<const UObject*>(AnimClass->GetDefaultObject());
			for (FStructProperty* NodeProp : AnimIface->GetAnimNodeProperties())
			{
				if (!NodeProp || !NodeProp->Struct) continue;
				const FString StructName = NodeProp->Struct->GetName();
				if (StructName.Contains(TEXT("CopyPoseFromMesh")))
				{
					bOutHasCopyPoseNode = true;
					if (ContainerObj)
					{
						if (const void* NodePtr = NodeProp->ContainerPtrToValuePtr<void>(ContainerObj))
						{
							bool bUseAttachedParent = false;
							if (const FBoolProperty* UseParentProp = CastField<FBoolProperty>(NodeProp->Struct->FindPropertyByName(TEXT("bUseAttachedParent"))))
							{
								bUseAttachedParent = UseParentProp->GetPropertyValue_InContainer(NodePtr);
							}

							bool bSourceValid = false;
							const UObject* SourceObj = nullptr;
							if (const FWeakObjectProperty* SourceWeakProp = CastField<FWeakObjectProperty>(NodeProp->Struct->FindPropertyByName(TEXT("SourceMeshComponent"))))
							{
								const FWeakObjectPtr SourceWeak = SourceWeakProp->GetPropertyValue_InContainer(NodePtr);
								bSourceValid = SourceWeak.IsValid();
								SourceObj = SourceWeak.Get();
							}
							else if (const FObjectPropertyBase* SourceObjProp = CastField<FObjectPropertyBase>(NodeProp->Struct->FindPropertyByName(TEXT("SourceMeshComponent"))))
							{
								SourceObj = SourceObjProp->GetObjectPropertyValue_InContainer(NodePtr);
								bSourceValid = (SourceObj != nullptr);
							}

							const bool bExplicitBodyTarget = (BodyComponent != nullptr && SourceObj == BodyComponent);
							const bool bAttachedParentBodyTarget = (!bSourceValid && bUseAttachedParent && bFaceAttachedToBody);
							if (bExplicitBodyTarget || bAttachedParentBodyTarget)
							{
								bOutCopyPoseTargetsBody = true;
							}
						}
					}
				}
				if (StructName.Contains(TEXT("RigLogic")))
				{
					bOutHasRigLogicNode = true;
				}
			}
		}

		static bool IsBoneDescendantOf(const FReferenceSkeleton& RefSkel, int32 BoneIdx, int32 AncestorIdx)
		{
			if (BoneIdx == INDEX_NONE || AncestorIdx == INDEX_NONE || BoneIdx == AncestorIdx) return false;
			int32 Cur = RefSkel.GetParentIndex(BoneIdx);
			int32 Guard = 0;
			while (Cur != INDEX_NONE && Guard++ < 256)
			{
				if (Cur == AncestorIdx) return true;
				const int32 Next = RefSkel.GetParentIndex(Cur);
				if (Next == Cur) break;
				Cur = Next;
			}
			return false;
		}

		static bool IsFacialBoneName(const FName BoneName)
		{
			const FString S = BoneName.ToString();
			return S.StartsWith(TEXT("FACIAL_"), ESearchCase::IgnoreCase) ||
				S.Contains(TEXT("jaw"), ESearchCase::IgnoreCase) ||
				S.Contains(TEXT("eyelid"), ESearchCase::IgnoreCase) ||
				S.Contains(TEXT("lip"), ESearchCase::IgnoreCase);
		}

		static bool HasFacialBones(const USkeletalMeshComponent* Skel)
		{
			if (!Skel || !Skel->GetSkeletalMeshAsset()) return false;
			const FReferenceSkeleton& Ref = Skel->GetSkeletalMeshAsset()->GetRefSkeleton();
			const int32 NumBones = Ref.GetNum();
			for (int32 b = 0; b < NumBones; ++b)
			{
				if (Ref.GetBoneName(b).ToString().StartsWith(TEXT("FACIAL_"), ESearchCase::IgnoreCase))
				{
					return true;
				}
			}
			return false;
		}

		static bool ClearExplicitCopyPoseBodySourceOnInstance(UAnimInstance* AnimInst, const USkeletalMeshComponent* BodyComponent)
		{
			if (!AnimInst || !BodyComponent) return false;
			const IAnimClassInterface* AnimIface = IAnimClassInterface::GetFromClass(AnimInst->GetClass());
			if (!AnimIface) return false;
			bool bClearedAny = false;
			for (FStructProperty* NodeProp : AnimIface->GetAnimNodeProperties())
			{
				if (!NodeProp || !NodeProp->Struct || !NodeProp->Struct->GetName().Contains(TEXT("CopyPoseFromMesh"))) continue;
				if (void* NodePtr = NodeProp->ContainerPtrToValuePtr<void>(AnimInst))
				{
					if (FWeakObjectProperty* SourceWeakProp = CastField<FWeakObjectProperty>(NodeProp->Struct->FindPropertyByName(TEXT("SourceMeshComponent"))))
					{
						const FWeakObjectPtr SourceWeak = SourceWeakProp->GetPropertyValue_InContainer(NodePtr);
						if (SourceWeak.Get() == BodyComponent)
						{
							SourceWeakProp->SetPropertyValue_InContainer(NodePtr, FWeakObjectPtr());
							bClearedAny = true;
						}
					}
					else if (FObjectPropertyBase* SourceObjProp = CastField<FObjectPropertyBase>(NodeProp->Struct->FindPropertyByName(TEXT("SourceMeshComponent"))))
					{
						if (SourceObjProp->GetObjectPropertyValue_InContainer(NodePtr) == BodyComponent)
						{
							SourceObjProp->SetObjectPropertyValue_InContainer(NodePtr, nullptr);
							bClearedAny = true;
						}
					}
				}
			}
			return bClearedAny;
		}

		static void DiscoverMetaHumanComponents(
			AActor* TargetActor,
			USkeletalMeshComponent*& OutBody,
			USkeletalMeshComponent*& OutFace,
			UActorComponent*& OutUafComp,
			TArray<UActorComponent*>* OutAllUafComps = nullptr)
		{
			OutBody = nullptr;
			OutFace = nullptr;
			OutUafComp = nullptr;
			if (OutAllUafComps) OutAllUafComps->Reset();
			if (!TargetActor) return;

			TArray<USkeletalMeshComponent*> SkelComps;
			TArray<UActorComponent*> UafCandidates;
			TArray<UActorComponent*> AllComps;
			TargetActor->GetComponents<UActorComponent>(AllComps);
			for (UActorComponent* Comp : AllComps)
			{
				if (!Comp) continue;
				const FString ClassName = Comp->GetClass() ? Comp->GetClass()->GetName() : FString();
				if (ClassName.Contains(TEXT("UAF")) || ClassName.Contains(TEXT("AnimNext")))
				{
					UafCandidates.Add(Comp);
				}
				if (USkeletalMeshComponent* Skel = Cast<USkeletalMeshComponent>(Comp))
				{
					SkelComps.Add(Skel);
				}
			}

			// Sort candidates deterministically by component name so TSet iteration order never causes nondeterminism
			UafCandidates.Sort([](const UActorComponent& A, const UActorComponent& B)
			{
				return A.GetName() < B.GetName();
			});
			if (UafCandidates.Num() > 0)
			{
				OutUafComp = UafCandidates[0];
				if (OutAllUafComps)
				{
					*OutAllUafComps = UafCandidates;
				}
			}

			SkelComps.Sort([](const USkeletalMeshComponent& A, const USkeletalMeshComponent& B)
			{
				return A.GetName() < B.GetName();
			});

			const ACharacter* AsChar = Cast<ACharacter>(TargetActor);
			const USkeletalMeshComponent* CharMesh = AsChar ? AsChar->GetMesh() : nullptr;

			// Pass 1: Deterministically score Face candidates:
			// (1) exact "Face" name, (3) non-follower FACIAL_* skeleton, (4) non-follower substring match, then follower fallback.
			int32 BestFaceScore = 0;
			for (USkeletalMeshComponent* Skel : SkelComps)
			{
				const bool bIsFollower = Skel->LeaderPoseComponent.IsValid();
				const FString CompName = Skel->GetName();
				const FString MeshName = Skel->GetSkeletalMeshAsset() ? Skel->GetSkeletalMeshAsset()->GetName() : FString();
				const bool bExactFace = CompName.Equals(TEXT("Face"), ESearchCase::IgnoreCase);
				const bool bNameHasFace = CompName.Contains(TEXT("Face"), ESearchCase::IgnoreCase);
				const bool bMeshHasFace = MeshName.Contains(TEXT("Face"), ESearchCase::IgnoreCase);
				const bool bFacialSkel = HasFacialBones(Skel);

				int32 Score = 0;
				if (bExactFace)
				{
					Score = bIsFollower ? 400 : 450;
				}
				else if (!bIsFollower && bFacialSkel)
				{
					Score = (bNameHasFace || bMeshHasFace) ? 320 : 300;
				}
				else if (!bIsFollower && (bNameHasFace || bMeshHasFace))
				{
					Score = bNameHasFace ? 220 : 200;
				}
				else if (bIsFollower && bFacialSkel)
				{
					Score = 120;
				}
				else if (bIsFollower && (bNameHasFace || bMeshHasFace))
				{
					Score = 100;
				}

				if (Score > BestFaceScore)
				{
					BestFaceScore = Score;
					OutFace = Skel;
				}
			}

			// Pass 2: Deterministically score Body candidates (excluding OutFace):
			// (1) exact "Body" name, (2) ACharacter::GetMesh(), (3) non-follower attach-parent/ancestor of Face,
			// (4) non-follower substring match, then non-follower / follower fallbacks.
			int32 BestBodyScore = 0;
			for (USkeletalMeshComponent* Skel : SkelComps)
			{
				if (Skel == OutFace) continue;

				const bool bIsFollower = Skel->LeaderPoseComponent.IsValid();
				const FString CompName = Skel->GetName();
				const FString MeshName = Skel->GetSkeletalMeshAsset() ? Skel->GetSkeletalMeshAsset()->GetName() : FString();
				const bool bExactBody = CompName.Equals(TEXT("Body"), ESearchCase::IgnoreCase);
				const bool bIsCharMesh = (CharMesh != nullptr && Skel == CharMesh);
				const bool bDirectFaceParent = (OutFace != nullptr && OutFace->GetAttachParent() == Skel);
				const bool bFaceAttachAncestor = (OutFace != nullptr && OutFace->IsAttachedTo(Skel));
				const bool bNameHasBody = CompName.Contains(TEXT("Body"), ESearchCase::IgnoreCase);
				const bool bMeshHasBody = MeshName.Contains(TEXT("Body"), ESearchCase::IgnoreCase);

				int32 Score = 0;
				if (bExactBody)
				{
					Score = bIsFollower ? 400 : 450;
				}
				else if (bIsCharMesh)
				{
					Score = 350;
				}
				else if (!bIsFollower && bFaceAttachAncestor)
				{
					Score = bDirectFaceParent ? 320 : 300;
				}
				else if (!bIsFollower && (bNameHasBody || bMeshHasBody))
				{
					Score = bNameHasBody ? 220 : 200;
				}
				else if (!bIsFollower)
				{
					Score = 100;
				}
				else if (bFaceAttachAncestor || bNameHasBody || bMeshHasBody)
				{
					Score = 60;
				}
				else
				{
					Score = 50;
				}

				if (Score > BestBodyScore)
				{
					BestBodyScore = Score;
					OutBody = Skel;
				}
			}
		}

		struct FUafReflectionScanState
		{
			AActor* OwnerActor = nullptr;
			int32 OwnerSkeletalMeshCompCount = 0;
			TSet<const UObject*> VisitedObjects;
			bool bFoundStaleOverridePath = false;
			bool bFoundMissingControlRigRefPoseSync = false;
			bool bFoundUnboundEditorMeshVars = false;
			TArray<FString> Notes;
			int32 VisitedCount = 0;
		};

		static constexpr int32 UafMaxScanDepth = 10;
		static constexpr int32 UafMaxVisitedObjects = 1024;

		static bool IsObjectInGameContent(const UObject* Obj)
		{
			if (!Obj) return false;
			// For scene actors/components placed inside a /Game/ map, check non-native Blueprint class packages
			// (e.g., /Game/MetaHumans/MyMH/BP_MyMH vs stock plugin /MetaHumanCharacterUAF/BuildPipeline/BP_MetaHuman_Legacy)
			// so placing a stock plugin Blueprint in a /Game/ level doesn't false-flag its plugin template UAF references,
			// while native /Script/ actors/components placed in /Game/ levels still fall back to their outermost package.
			if (const AActor* Act = Cast<AActor>(Obj))
			{
				const UPackage* ClsPkg = Act->GetClass() ? Act->GetClass()->GetOutermost() : nullptr;
				if (ClsPkg && !ClsPkg->GetName().StartsWith(TEXT("/Script/")))
				{
					return ClsPkg->GetName().StartsWith(TEXT("/Game/"));
				}
			}
			else if (const UActorComponent* Comp = Cast<UActorComponent>(Obj))
			{
				if (const AActor* Owner = Comp->GetOwner())
				{
					const UPackage* OwnerClsPkg = Owner->GetClass() ? Owner->GetClass()->GetOutermost() : nullptr;
					if (OwnerClsPkg && !OwnerClsPkg->GetName().StartsWith(TEXT("/Script/")))
					{
						return OwnerClsPkg->GetName().StartsWith(TEXT("/Game/"));
					}
				}
				const UPackage* CompClsPkg = Comp->GetClass() ? Comp->GetClass()->GetOutermost() : nullptr;
				if (CompClsPkg && !CompClsPkg->GetName().StartsWith(TEXT("/Script/")))
				{
					return CompClsPkg->GetName().StartsWith(TEXT("/Game/"));
				}
			}
			const UPackage* Pkg = Obj->GetOutermost();
			return Pkg && Pkg->GetName().StartsWith(TEXT("/Game/"));
		}

		static void InspectStringValueForUafIssues(const FString& Value, const FString& ContextLabel, bool bOwnerInGameContent, FUafReflectionScanState& State)
		{
			if (Value.Contains(TEXT("/MetaHumanCharacter/Animation/UAF/"), ESearchCase::IgnoreCase))
			{
				State.bFoundStaleOverridePath = true;
				State.Notes.AddUnique(FString::Printf(TEXT("Stale UAF path in %s: %s"), *ContextLabel, *Value));
			}
			else if (bOwnerInGameContent && Value.Contains(TEXT("/MetaHumanCharacterUAF/Animation/UAF/"), ESearchCase::IgnoreCase))
			{
				State.bFoundStaleOverridePath = true;
				State.Notes.AddUnique(FString::Printf(TEXT("Un-relinked plugin UAF template path in /Game/ asset %s: %s"), *ContextLabel, *Value));
			}
		}

		static bool IsEditableNonTransientObjectProperty(const FProperty* Prop)
		{
			const FObjectProperty* ObjProp = CastField<FObjectProperty>(Prop);
			if (!ObjProp) return false; // excludes FSoftObjectProperty, FWeakObjectProperty, FLazyObjectProperty
			if (CastField<FClassProperty>(Prop) != nullptr) return false; // FClassProperty inherits from FObjectProperty
			if (ObjProp->HasAnyPropertyFlags(CPF_Transient)) return false;
			if (!ObjProp->HasAnyPropertyFlags(CPF_Edit | CPF_BlueprintVisible)) return false;
			return true;
		}

		static void ScanStructPropertiesForUafIssues(const UStruct* Struct, const void* ContainerPtr, const FString& Prefix, int32 Depth, bool bOwnerInGameContent, bool bInsidePropertyBag, FUafReflectionScanState& State);

		static void ScanObjectForUafIssues(const UObject* Obj, const FString& Prefix, int32 Depth, FUafReflectionScanState& State)
		{
			if (!Obj || Depth > UafMaxScanDepth || State.VisitedCount >= UafMaxVisitedObjects) return;
			if (State.VisitedObjects.Contains(Obj)) return;
			State.VisitedObjects.Add(Obj);
			++State.VisitedCount;

			const bool bObjInGame = IsObjectInGameContent(Obj);
			const FString PathName = Obj->GetPathName();
			InspectStringValueForUafIssues(PathName, Prefix, false, State);
			ScanStructPropertiesForUafIssues(Obj->GetClass(), Obj, Prefix, Depth, bObjInGame, /*bInsidePropertyBag=*/false, State);
		}

		static void ScanSinglePropertyValue(const FProperty* Prop, const void* ValuePtr, const FString& ContextLabel, int32 Depth, bool bOwnerInGameContent, bool bInsidePropertyBag, FUafReflectionScanState& State)
		{
			if (!Prop || !ValuePtr || Depth > UafMaxScanDepth) return;
			const FString PropName = Prop->GetName();

			if (const FBoolProperty* BoolProp = CastField<FBoolProperty>(Prop))
			{
				const bool bVal = BoolProp->GetPropertyValue(ValuePtr);
				if (PropName.Equals(TEXT("bSetRefPoseFromSkeleton"), ESearchCase::IgnoreCase) && !bVal)
				{
					State.bFoundMissingControlRigRefPoseSync = true;
					State.Notes.AddUnique(FString::Printf(TEXT("%s.bSetRefPoseFromSkeleton == false"), *ContextLabel));
				}
				else if (PropName.Equals(TEXT("bResetInputPoseToInitial"), ESearchCase::IgnoreCase) && bVal)
				{
					State.bFoundMissingControlRigRefPoseSync = true;
					State.Notes.AddUnique(FString::Printf(TEXT("%s.bResetInputPoseToInitial == true"), *ContextLabel));
				}
			}
			else if (const FStrProperty* StrProp = CastField<FStrProperty>(Prop))
			{
				InspectStringValueForUafIssues(StrProp->GetPropertyValue(ValuePtr), ContextLabel, bOwnerInGameContent, State);
			}
			else if (const FNameProperty* NameProp = CastField<FNameProperty>(Prop))
			{
				InspectStringValueForUafIssues(NameProp->GetPropertyValue(ValuePtr).ToString(), ContextLabel, bOwnerInGameContent, State);
			}
			else if (const FTextProperty* TextProp = CastField<FTextProperty>(Prop))
			{
				InspectStringValueForUafIssues(TextProp->GetPropertyValue(ValuePtr).ToString(), ContextLabel, bOwnerInGameContent, State);
			}
			else if (const FSoftObjectProperty* SoftObjProp = CastField<FSoftObjectProperty>(Prop))
			{
				const FSoftObjectPtr SoftPtr = SoftObjProp->GetPropertyValue(ValuePtr);
				InspectStringValueForUafIssues(SoftPtr.ToSoftObjectPath().ToString(), ContextLabel, bOwnerInGameContent, State);
			}
			else if (const FStructProperty* StructProp = CastField<FStructProperty>(Prop))
			{
				if (StructProp->Struct == TBaseStructure<FSoftObjectPath>::Get())
				{
					const FSoftObjectPath* PathPtr = static_cast<const FSoftObjectPath*>(ValuePtr);
					InspectStringValueForUafIssues(PathPtr->ToString(), ContextLabel, bOwnerInGameContent, State);
				}
				else if (StructProp->Struct == FComponentReference::StaticStruct())
				{
					// Real UE 5.9 UUAFComponent stores mesh bindings in FComponentReference OutputComponent & Inputs[].Component.
					// NOTE: UE 5.9 FBaseComponentReference::ExtractComponent returns OwnerActor->GetRootComponent() when
					// ComponentProperty==NAME_None && PathToComponent.IsEmpty(), so we must check BOTH unset state AND expected component type!
					const bool bIsOutputRef = PropName.Equals(TEXT("OutputComponent"), ESearchCase::IgnoreCase);
					const bool bIsInputRef = (Depth <= 3 && PropName.Equals(TEXT("Component"), ESearchCase::IgnoreCase));
					if (bIsOutputRef || bIsInputRef)
					{
						const FComponentReference* CompRef = static_cast<const FComponentReference*>(ValuePtr);
						const bool bIsExplicitlyUnset = !CompRef ||
							(CompRef->ComponentProperty.IsNone() && CompRef->PathToComponent.IsEmpty() && !CompRef->OverrideComponent.IsValid());
						// UE 5.9 AnimNextComponent.cpp:1415-1419: an unset OutputComponent validly falls back to the
						// sole USkeletalMeshComponent on a single-mesh actor; only flag unset OutputComponent when
						// OwnerActor has 0 or >1 SkeletalMeshComponents (ambiguous multi-mesh MetaHuman Body+Face).
						if (bIsOutputRef && bIsExplicitlyUnset && State.OwnerSkeletalMeshCompCount == 1)
						{
							return;
						}
						const UActorComponent* Resolved = (!bIsExplicitlyUnset && State.OwnerActor) ? CompRef->GetComponent(State.OwnerActor) : nullptr;
						bool bValidTargetType = false;
						if (Resolved)
						{
							if (bIsOutputRef)
							{
								bValidTargetType = Resolved->IsA<USkeletalMeshComponent>();
							}
							else
							{
								const FString ClsName = Resolved->GetClass() ? Resolved->GetClass()->GetName() : FString();
								bValidTargetType = Resolved->IsA<USkeletalMeshComponent>() ||
									ClsName.Contains(TEXT("UAF"), ESearchCase::IgnoreCase) ||
									ClsName.Contains(TEXT("AnimNext"), ESearchCase::IgnoreCase);
							}
						}
						if (bIsExplicitlyUnset || !bValidTargetType)
						{
							State.bFoundUnboundEditorMeshVars = true;
							State.Notes.AddUnique(FString::Printf(TEXT("Unbound FComponentReference %s"), *ContextLabel));
						}
					}
				}
				else if (StructProp->Struct == FInstancedPropertyBag::StaticStruct() ||
					(StructProp->Struct && StructProp->Struct->GetName().Equals(TEXT("InstancedPropertyBag"), ESearchCase::IgnoreCase)))
				{
					// Real UE 5.9 UUAFSystem::VariableDefaults / InputVariableDefaults hold BodyMesh/FaceMesh in FInstancedPropertyBag at Depth 4+
					const FInstancedPropertyBag* Bag = static_cast<const FInstancedPropertyBag*>(ValuePtr);
					if (Bag && Bag->IsValid())
					{
						const FConstStructView BagVal = Bag->GetValue();
						if (BagVal.IsValid() && BagVal.GetScriptStruct() && BagVal.GetMemory())
						{
							ScanStructPropertiesForUafIssues(
								BagVal.GetScriptStruct(),
								BagVal.GetMemory(),
								FString::Printf(TEXT("%s<PropertyBag>"), *ContextLabel),
								Depth + 1,
								bOwnerInGameContent,
								/*bInsidePropertyBag=*/true,
								State);
						}
					}
				}
				else if (StructProp->Struct &&
					(StructProp->Struct == FInstancedStruct::StaticStruct() ||
					 StructProp->Struct->IsChildOf(FInstancedStruct::StaticStruct()) ||
					 StructProp->Struct->GetName().Equals(TEXT("InstancedStruct"), ESearchCase::IgnoreCase)))
				{
					const FInstancedStruct* InstStruct = static_cast<const FInstancedStruct*>(ValuePtr);
					if (InstStruct && InstStruct->IsValid() && InstStruct->GetScriptStruct() && InstStruct->GetMemory())
					{
						ScanStructPropertiesForUafIssues(
							InstStruct->GetScriptStruct(),
							InstStruct->GetMemory(),
							FString::Printf(TEXT("%s<%s>"), *ContextLabel, *InstStruct->GetScriptStruct()->GetName()),
							Depth + 1,
							bOwnerInGameContent,
							bInsidePropertyBag,
							State);
					}
				}
				else if (StructProp->Struct)
				{
					ScanStructPropertiesForUafIssues(StructProp->Struct, ValuePtr, ContextLabel, Depth + 1, bOwnerInGameContent, bInsidePropertyBag, State);
				}
			}
			else if (const FObjectPropertyBase* ObjProp = CastField<FObjectPropertyBase>(Prop))
			{
				const UObject* SubObj = ObjProp->GetObjectPropertyValue(ValuePtr);
				const bool bNameMatchesMeshVar =
					PropName.Contains(TEXT("BodyMesh"), ESearchCase::IgnoreCase) ||
					PropName.Contains(TEXT("FaceMesh"), ESearchCase::IgnoreCase) ||
					PropName.Contains(TEXT("TargetMesh"), ESearchCase::IgnoreCase) ||
					PropName.Contains(TEXT("SkeletalMeshComponent"), ESearchCase::IgnoreCase);
				const bool bLooksLikeMeshVar = bNameMatchesMeshVar &&
					((bInsidePropertyBag && CastField<FClassProperty>(Prop) == nullptr) ||
					 (IsEditableNonTransientObjectProperty(Prop) && Depth <= 1) ||
					 (PropName.Equals(TEXT("CachedSkeletalMeshComponent"), ESearchCase::IgnoreCase) && Depth <= 1));
				if (bLooksLikeMeshVar && SubObj == nullptr)
				{
					State.bFoundUnboundEditorMeshVars = true;
					State.Notes.AddUnique(FString::Printf(TEXT("Unbound null mesh var %s"), *ContextLabel));
				}
				if (SubObj && CastField<FClassProperty>(Prop) == nullptr && !SubObj->IsA<UClass>())
				{
					InspectStringValueForUafIssues(SubObj->GetPathName(), ContextLabel, bOwnerInGameContent, State);
					const FString SubClassName = SubObj->GetClass() ? SubObj->GetClass()->GetName() : FString();
					const bool bFollow =
						SubClassName.Contains(TEXT("UAF"), ESearchCase::IgnoreCase) ||
						SubClassName.Contains(TEXT("AnimNext"), ESearchCase::IgnoreCase) ||
						SubClassName.Contains(TEXT("RigVM"), ESearchCase::IgnoreCase) ||
						SubClassName.Contains(TEXT("ControlRig"), ESearchCase::IgnoreCase) ||
						SubClassName.Contains(TEXT("PostProcessAnimation"), ESearchCase::IgnoreCase) ||
						SubObj->GetName().Contains(TEXT("MetaHuman"), ESearchCase::IgnoreCase);
					if (bFollow)
					{
						ScanObjectForUafIssues(SubObj, ContextLabel, Depth + 1, State);
					}
				}
			}
			else if (const FArrayProperty* ArrProp = CastField<FArrayProperty>(Prop))
			{
				FScriptArrayHelper ArrHelper(ArrProp, ValuePtr);
				const int32 MaxElems = FMath::Min(ArrHelper.Num(), 128);
				for (int32 i = 0; i < MaxElems; ++i)
				{
					ScanSinglePropertyValue(ArrProp->Inner, ArrHelper.GetRawPtr(i),
						FString::Printf(TEXT("%s[%d]"), *ContextLabel, i), Depth + 1, bOwnerInGameContent, bInsidePropertyBag, State);
				}
			}
			else if (const FMapProperty* MapProp = CastField<FMapProperty>(Prop))
			{
				FScriptMapHelper MapHelper(MapProp, ValuePtr);
				int32 Seen = 0;
				for (int32 SparseIdx = 0; SparseIdx < MapHelper.GetMaxIndex() && Seen < 128; ++SparseIdx)
				{
					if (!MapHelper.IsValidIndex(SparseIdx)) continue;
					++Seen;
					ScanSinglePropertyValue(MapProp->KeyProp, MapHelper.GetKeyPtr(SparseIdx),
						FString::Printf(TEXT("%s.Key[%d]"), *ContextLabel, SparseIdx), Depth + 1, bOwnerInGameContent, bInsidePropertyBag, State);
					ScanSinglePropertyValue(MapProp->ValueProp, MapHelper.GetValuePtr(SparseIdx),
						FString::Printf(TEXT("%s.Val[%d]"), *ContextLabel, SparseIdx), Depth + 1, bOwnerInGameContent, bInsidePropertyBag, State);
				}
			}
			else if (const FSetProperty* SetProp = CastField<FSetProperty>(Prop))
			{
				FScriptSetHelper SetHelper(SetProp, ValuePtr);
				int32 Seen = 0;
				for (int32 SparseIdx = 0; SparseIdx < SetHelper.GetMaxIndex() && Seen < 128; ++SparseIdx)
				{
					if (!SetHelper.IsValidIndex(SparseIdx)) continue;
					++Seen;
					ScanSinglePropertyValue(SetProp->ElementProp, SetHelper.GetElementPtr(SparseIdx),
						FString::Printf(TEXT("%s{%d}"), *ContextLabel, SparseIdx), Depth + 1, bOwnerInGameContent, bInsidePropertyBag, State);
				}
			}
		}

		static void ScanStructPropertiesForUafIssues(const UStruct* Struct, const void* ContainerPtr, const FString& Prefix, int32 Depth, bool bOwnerInGameContent, bool bInsidePropertyBag, FUafReflectionScanState& State)
		{
			if (!Struct || !ContainerPtr || Depth > UafMaxScanDepth) return;
			for (TFieldIterator<FProperty> It(Struct); It; ++It)
			{
				const FProperty* Prop = *It;
				if (!Prop) continue;
				const void* ValPtr = Prop->ContainerPtrToValuePtr<void>(ContainerPtr);
				ScanSinglePropertyValue(Prop, ValPtr, FString::Printf(TEXT("%s.%s"), *Prefix, *Prop->GetName()), Depth, bOwnerInGameContent, bInsidePropertyBag, State);
			}
		}

		static bool WriteComponentSpaceTransformsAndFinalize(USkeletalMeshComponent* Comp, const TArray<FTransform>& NewCS)
		{
			if (!Comp || !Comp->GetSkeletalMeshAsset() || NewCS.IsEmpty()) return false;
			if (Comp->GetNumComponentSpaceTransforms() != NewCS.Num())
			{
				Comp->AllocateTransformData();
			}
			TArray<FTransform>& EditableCS = Comp->GetEditableComponentSpaceTransforms();
			if (EditableCS.Num() != NewCS.Num())
			{
				return false;
			}
			EditableCS = NewCS;
#if WITH_EDITOR
			FSkinnedMeshProtectedAccessor::MarkAllValidMeshPoseTransforms(Comp, NewCS.Num());
			Comp->ApplyEditedComponentSpaceTransforms();
#else
			FSkinnedMeshProtectedAccessor::MarkNeedFlipAndFinalize(Comp);
			FSkinnedMeshProtectedAccessor::MarkAllValidMeshPoseTransforms(Comp, NewCS.Num());
			Comp->InvalidateCachedBounds();
			Comp->UpdateBounds();
			Comp->MarkRenderTransformDirty();
			Comp->MarkRenderDynamicDataDirty();
			Comp->RefreshFollowerComponents();
#endif
			return FSkinnedMeshProtectedAccessor::ReadOwnHasValidBoneTransform(Comp);
		}
	} // namespace PoseIntegrityDetail

	FMetaHumanFaceBodyPoseDriftReport AuditMetaHumanFaceBodyPoseDrift(
		USkeletalMeshComponent* BodyComponent,
		USkeletalMeshComponent* FaceComponent,
		float MaxAllowedHeadShiftMm,
		float MaxAllowedHeadRotDriftDeg,
		const FString& OptionalDiagnosticStripPngPath,
		int32 Resolution)
	{
		FMetaHumanFaceBodyPoseDriftReport Report;
		Report.bUsedHardwareRhi = (!GUsingNullRHI && GDynamicRHI != nullptr && FApp::CanEverRender());

		if (!BodyComponent || !FaceComponent ||
			!BodyComponent->GetSkeletalMeshAsset() || !FaceComponent->GetSkeletalMeshAsset())
		{
			Report.bPassed = false;
			Report.FailureCodes.AddUnique(TEXT("HEAD_POSE_INVALID_COMPONENTS"));
			Report.SummaryLog = TEXT("[AgentDataOptics — FaceBodyPoseDrift] FAIL: BodyComponent, FaceComponent, or their SkeletalMesh assets are null.");
			return Report;
		}

		USkeletalMesh* BodyMesh = BodyComponent->GetSkeletalMeshAsset();
		USkeletalMesh* FaceMesh = FaceComponent->GetSkeletalMeshAsset();
		Report.BodyName = FString::Printf(TEXT("%s (%s)"), *BodyComponent->GetName(), *BodyMesh->GetName());
		Report.FaceName = FString::Printf(TEXT("%s (%s)"), *FaceComponent->GetName(), *FaceMesh->GetName());

		Report.bFaceAttachedToBody = FaceComponent->IsAttachedTo(BodyComponent);

		// Reflection-inspect main AnimClass & PostProcessInstance for CopyPoseFromMesh and RigLogic
		bool bMainCopyPose = false;
		bool bMainCopyPoseTargetsBody = false;
		bool bMainRigLogic = false;
		if (FaceComponent->GetAnimationMode() == EAnimationMode::AnimationBlueprint &&
			FaceComponent->bEnableAnimation && FaceComponent->AnimClass != nullptr)
		{
			PoseIntegrityDetail::InspectAnimClassForCopyPoseAndRigLogic(
				FaceComponent->AnimClass, FaceComponent->GetAnimInstance(),
				BodyComponent, Report.bFaceAttachedToBody,
				bMainCopyPose, bMainCopyPoseTargetsBody, bMainRigLogic);
		}

		bool bPpCopyPose = false;
		bool bPpCopyPoseTargetsBody = false;
		bool bPpRigLogic = false;
		if (FaceComponent->bEnableAnimation && !FaceComponent->GetDisablePostProcessBlueprint())
		{
			if (UAnimInstance* PostInst = FaceComponent->GetPostProcessInstance())
			{
				PoseIntegrityDetail::InspectAnimClassForCopyPoseAndRigLogic(
					PostInst->GetClass(), PostInst,
					BodyComponent, Report.bFaceAttachedToBody,
					bPpCopyPose, bPpCopyPoseTargetsBody, bPpRigLogic);
			}
			else if (UClass* PostBpClass = FaceMesh->GetPostProcessAnimBlueprint().Get())
			{
				PoseIntegrityDetail::InspectAnimClassForCopyPoseAndRigLogic(
					PostBpClass, nullptr,
					BodyComponent, Report.bFaceAttachedToBody,
					bPpCopyPose, bPpCopyPoseTargetsBody, bPpRigLogic);
			}
		}

		Report.bFaceRunsCopyPoseFromParent = bMainCopyPoseTargetsBody || bPpCopyPoseTargetsBody;
		Report.bFaceRunsRigLogic = bMainRigLogic || bPpRigLogic;

		const FReferenceSkeleton& BodyRef = BodyMesh->GetRefSkeleton();
		const FReferenceSkeleton& FaceRef = FaceMesh->GetRefSkeleton();
		TArray<FTransform> BodyRefCS;
		TArray<FTransform> FaceRefCS;
		PoseIntegrityDetail::ComputeRefSkeletonComponentSpace(BodyRef, BodyRefCS);
		PoseIntegrityDetail::ComputeRefSkeletonComponentSpace(FaceRef, FaceRefCS);

		TArray<FTransform> BodyLiveCS;
		TArray<FTransform> FaceLiveCS;
		TBitArray<> BodyEvalMask;
		TBitArray<> FaceEvalMask;
		const bool bHasBodyLive = PoseIntegrityDetail::ResolveComponentSpaceTransforms(BodyComponent, BodyLiveCS, BodyEvalMask) &&
			(BodyLiveCS.Num() == BodyRefCS.Num() && BodyLiveCS.Num() > 0);
		const bool bHasFaceLive = PoseIntegrityDetail::ResolveComponentSpaceTransforms(FaceComponent, FaceLiveCS, FaceEvalMask) &&
			(FaceLiveCS.Num() == FaceRefCS.Num() && FaceLiveCS.Num() > 0);

		static const TCHAR* StructuralBoneNames[] = {
			TEXT("pelvis"),
			TEXT("spine_01"), TEXT("spine_02"), TEXT("spine_03"), TEXT("spine_04"), TEXT("spine_05"),
			TEXT("clavicle_l"), TEXT("clavicle_r"),
			TEXT("neck_01"), TEXT("neck_02"), TEXT("head")
		};
		static const TCHAR* RbfDriverBoneNames[] = {
			TEXT("neck_01"), TEXT("neck_02"), TEXT("head"), TEXT("clavicle_l"), TEXT("clavicle_r")
		};

		const TArray<FTransform>& FaceRefLocal = FaceRef.GetRefBonePose();

		for (const TCHAR* NameStr : StructuralBoneNames)
		{
			const FName BName(NameStr);
			const int32 BodyIdx = BodyRef.FindBoneIndex(BName);
			const int32 FaceIdx = FaceRef.FindBoneIndex(BName);
			if (BodyIdx == INDEX_NONE || FaceIdx == INDEX_NONE) continue;

			++Report.SharedStructuralBoneCount;
			const float RefPosDeltaMm = static_cast<float>(FVector::Distance(BodyRefCS[BodyIdx].GetLocation(), FaceRefCS[FaceIdx].GetLocation()) * 10.0);
			const float RefRotDeltaDeg = PoseIntegrityDetail::QuatAngularDistanceDeg(BodyRefCS[BodyIdx].GetRotation(), FaceRefCS[FaceIdx].GetRotation());

			if (RefPosDeltaMm > Report.MaxSharedRefBoneDeltaMm)
			{
				Report.MaxSharedRefBoneDeltaMm = RefPosDeltaMm;
				Report.WorstSharedRefBoneName = BName.ToString();
			}
			if (BName == FName(TEXT("head")))
			{
				Report.RefSkeletonHeadDeltaMm = RefPosDeltaMm;
				Report.RefSkeletonHeadRotDeltaDeg = RefRotDeltaDeg;
			}
		}

		// Live RBF driver bone neutral local-rotation offset vs Face DNA RefPose
		bool bHasNonFiniteLiveFaceTransform = false;
		auto IsFaceBoneEvaluated = [&FaceEvalMask](int32 Idx) -> bool
		{
			return !FaceEvalMask.IsValidIndex(Idx) || FaceEvalMask[Idx];
		};
		auto IsBodyBoneEvaluated = [&BodyEvalMask](int32 Idx) -> bool
		{
			return !BodyEvalMask.IsValidIndex(Idx) || BodyEvalMask[Idx];
		};
		if (bHasFaceLive)
		{
			for (const TCHAR* NameStr : RbfDriverBoneNames)
			{
				const FName BName(NameStr);
				const int32 FaceIdx = FaceRef.FindBoneIndex(BName);
				if (FaceIdx == INDEX_NONE || !FaceLiveCS.IsValidIndex(FaceIdx) || !FaceRefLocal.IsValidIndex(FaceIdx)) continue;
				if (!IsFaceBoneEvaluated(FaceIdx)) continue;

				const int32 ParentIdx = FaceRef.GetParentIndex(FaceIdx);
				if (ParentIdx != INDEX_NONE && !IsFaceBoneEvaluated(ParentIdx)) continue;
				const bool bSelfFinite = PoseIntegrityDetail::IsFiniteTransform(FaceLiveCS[FaceIdx]);
				const bool bParentFinite = (ParentIdx == INDEX_NONE || !FaceLiveCS.IsValidIndex(ParentIdx) || PoseIntegrityDetail::IsFiniteTransform(FaceLiveCS[ParentIdx]));
				if (!bSelfFinite || !bParentFinite)
				{
					bHasNonFiniteLiveFaceTransform = true;
					Report.MaxRbfDriverNeutralRotDeltaDeg = 180.0f;
					continue;
				}
				const FTransform LiveLocal = (ParentIdx != INDEX_NONE && FaceLiveCS.IsValidIndex(ParentIdx))
					? FaceLiveCS[FaceIdx].GetRelativeTransform(FaceLiveCS[ParentIdx])
					: FaceLiveCS[FaceIdx];
				const float RotDriftDeg = PoseIntegrityDetail::QuatAngularDistanceDeg(LiveLocal.GetRotation(), FaceRefLocal[FaceIdx].GetRotation());
				Report.MaxRbfDriverNeutralRotDeltaDeg = FMath::Max(Report.MaxRbfDriverNeutralRotDeltaDeg, RotDriftDeg);
			}
		}

		const int32 FaceHeadIdx = FaceRef.FindBoneIndex(FName(TEXT("head")));
		const int32 BodyHeadIdx = BodyRef.FindBoneIndex(FName(TEXT("head")));

		if (bHasFaceLive && FaceHeadIdx != INDEX_NONE && FaceRefCS.IsValidIndex(FaceHeadIdx) && IsFaceBoneEvaluated(FaceHeadIdx))
		{
			if (!PoseIntegrityDetail::IsFiniteTransform(FaceLiveCS[FaceHeadIdx]))
			{
				bHasNonFiniteLiveFaceTransform = true;
				Report.LiveHeadShiftFromDnaRefMm = 9999.0f;
				Report.LiveHeadRotShiftFromDnaRefDeg = 180.0f;
				Report.LiveNeckShearMm = 9999.0f;
			}
			else
			{
				const double HeadDistMm = FVector::Distance(FaceLiveCS[FaceHeadIdx].GetLocation(), FaceRefCS[FaceHeadIdx].GetLocation()) * 10.0;
				Report.LiveHeadShiftFromDnaRefMm = FMath::IsFinite(HeadDistMm) ? static_cast<float>(HeadDistMm) : 9999.0f;
				Report.LiveHeadRotShiftFromDnaRefDeg = PoseIntegrityDetail::QuatAngularDistanceDeg(
					FaceLiveCS[FaceHeadIdx].GetRotation(), FaceRefCS[FaceHeadIdx].GetRotation());

				// Rotation-invariant direct-parent neck shear: evaluate each joint in (head, neck_02, neck_01) strictly
				// relative to its direct parent bone so rigid rotation of neck_02 or neck_01 never false-positives!
				static const TCHAR* NeckChainNames[] = { TEXT("head"), TEXT("neck_02"), TEXT("neck_01") };
				for (const TCHAR* JointName : NeckChainNames)
				{
					const int32 JointIdx = FaceRef.FindBoneIndex(FName(JointName));
					if (JointIdx == INDEX_NONE || !FaceLiveCS.IsValidIndex(JointIdx) || !FaceRefCS.IsValidIndex(JointIdx) || !IsFaceBoneEvaluated(JointIdx))
					{
						continue;
					}
					const int32 DirectParentIdx = FaceRef.GetParentIndex(JointIdx);
					if (DirectParentIdx == INDEX_NONE || !FaceLiveCS.IsValidIndex(DirectParentIdx) || !FaceRefCS.IsValidIndex(DirectParentIdx) || !IsFaceBoneEvaluated(DirectParentIdx))
					{
						continue;
					}
					if (!PoseIntegrityDetail::IsFiniteTransform(FaceLiveCS[JointIdx]) ||
						!PoseIntegrityDetail::IsFiniteTransform(FaceLiveCS[DirectParentIdx]))
					{
						bHasNonFiniteLiveFaceTransform = true;
						Report.LiveNeckShearMm = 9999.0f;
					}
					else
					{
						const FVector LiveInParent = FaceLiveCS[JointIdx].GetRelativeTransform(FaceLiveCS[DirectParentIdx]).GetLocation();
						const FVector RefInParent = FaceRefCS[JointIdx].GetRelativeTransform(FaceRefCS[DirectParentIdx]).GetLocation();
						const double JointShearMm = FVector::Distance(LiveInParent, RefInParent) * 10.0;
						Report.LiveNeckShearMm = FMath::Max(Report.LiveNeckShearMm, FMath::IsFinite(JointShearMm) ? static_cast<float>(JointShearMm) : 9999.0f);
					}
				}

				if (bHasBodyLive && BodyHeadIdx != INDEX_NONE && BodyLiveCS.IsValidIndex(BodyHeadIdx) &&
					IsBodyBoneEvaluated(BodyHeadIdx) &&
					PoseIntegrityDetail::IsFiniteTransform(BodyLiveCS[BodyHeadIdx]))
				{
					const FVector FaceHeadWorld = FaceComponent->GetComponentTransform().TransformPosition(FaceLiveCS[FaceHeadIdx].GetLocation());
					const FVector BodyHeadWorld = BodyComponent->GetComponentTransform().TransformPosition(BodyLiveCS[BodyHeadIdx].GetLocation());
					const double MatchMm = FVector::Distance(FaceHeadWorld, BodyHeadWorld) * 10.0;
					Report.LiveHeadMatchToBodyMm = FMath::IsFinite(MatchMm) ? static_cast<float>(MatchMm) : 9999.0f;
				}
			}
		}

		// Determine if Body itself is actively animated away from bind pose so a healthy, matched, animated MetaHuman
		// faithfully following Body does not false-trigger neutral-pose drift or spurious RBF offset errors!
		bool bBodyIsAtBindPose = true;
		if (bHasBodyLive && BodyHeadIdx != INDEX_NONE && BodyLiveCS.IsValidIndex(BodyHeadIdx) && BodyRefCS.IsValidIndex(BodyHeadIdx) &&
			IsBodyBoneEvaluated(BodyHeadIdx) &&
			PoseIntegrityDetail::IsFiniteTransform(BodyLiveCS[BodyHeadIdx]))
		{
			const float BodyHeadShiftMm = static_cast<float>(FVector::Distance(BodyLiveCS[BodyHeadIdx].GetLocation(), BodyRefCS[BodyHeadIdx].GetLocation()) * 10.0);
			const float BodyHeadRotDeg = PoseIntegrityDetail::QuatAngularDistanceDeg(BodyLiveCS[BodyHeadIdx].GetRotation(), BodyRefCS[BodyHeadIdx].GetRotation());
			if (BodyHeadShiftMm > MaxAllowedHeadShiftMm || BodyHeadRotDeg > MaxAllowedHeadRotDriftDeg)
			{
				bBodyIsAtBindPose = false;
			}
		}

		// Evaluate failure codes
		if (!bHasFaceLive || bHasNonFiniteLiveFaceTransform)
		{
			Report.FailureCodes.AddUnique(TEXT("HEAD_POSE_INVALID_COMPONENTS"));
		}
		const bool bRefSkeletonMismatch =
			(Report.RefSkeletonHeadDeltaMm > MaxAllowedHeadShiftMm) ||
			(Report.RefSkeletonHeadRotDeltaDeg > MaxAllowedHeadRotDriftDeg) ||
			(Report.MaxSharedRefBoneDeltaMm > MaxAllowedHeadShiftMm);

		const bool bLiveHeadDrifted =
			(Report.LiveHeadShiftFromDnaRefMm > MaxAllowedHeadShiftMm) ||
			(Report.LiveHeadRotShiftFromDnaRefDeg > MaxAllowedHeadRotDriftDeg);

		const bool bFaceCoupledToBody = Report.bFaceAttachedToBody || Report.bFaceRunsCopyPoseFromParent;
		const bool bHeadDesyncedFromBody = bHasBodyLive && (Report.LiveHeadMatchToBodyMm > MaxAllowedHeadShiftMm);
		const bool bExpectNeutralPose = bRefSkeletonMismatch || bBodyIsAtBindPose || bHeadDesyncedFromBody;

		if (bFaceCoupledToBody && bRefSkeletonMismatch)
		{
			Report.FailureCodes.AddUnique(TEXT("METAHUMAN_HEAD_BODY_REFSKELETON_MISMATCH"));
			if (Report.bFaceRunsCopyPoseFromParent || bLiveHeadDrifted)
			{
				Report.FailureCodes.AddUnique(TEXT("METAHUMAN_WHOLE_RIG_HEAD_DRIVEN_BY_UNMATCHED_BODY"));
			}
		}
		else if (Report.bFaceRunsCopyPoseFromParent && bLiveHeadDrifted && bExpectNeutralPose)
		{
			Report.FailureCodes.AddUnique(TEXT("METAHUMAN_WHOLE_RIG_HEAD_DRIVEN_BY_UNMATCHED_BODY"));
		}

		if (Report.LiveNeckShearMm > MaxAllowedHeadShiftMm)
		{
			Report.FailureCodes.AddUnique(TEXT("METAHUMAN_FACE_NECK_STRETCH_FROM_BODY_COPY"));
		}

		if (Report.MaxRbfDriverNeutralRotDeltaDeg > MaxAllowedHeadRotDriftDeg && bExpectNeutralPose)
		{
			Report.FailureCodes.AddUnique(TEXT("METAHUMAN_FACE_SPURIOUS_RBF_DRIVER_OFFSET"));
		}

		Report.bPassed = Report.FailureCodes.IsEmpty();

		if (!OptionalDiagnosticStripPngPath.IsEmpty() && Report.bUsedHardwareRhi && FaceComponent->GetWorld())
		{
			const FVector HeadWorld = (FaceHeadIdx != INDEX_NONE)
				? FaceComponent->GetSocketLocation(FName(TEXT("head")))
				: FaceComponent->Bounds.Origin;
			const FVector CompFwd = FaceComponent->GetComponentTransform().TransformVectorNoScale(FVector(0.0, 1.0, 0.0)).GetSafeNormal();
			const FVector CamLoc = HeadWorld + CompFwd * 55.0 + FVector(12.0, 0.0, 4.0);
			const FRotator CamRot = (HeadWorld - CamLoc).Rotation();
			const FMeshValidationStamp Stamp = RunMeshDataOptics(
				FaceComponent, HeadWorld, CompFwd, 16.0f,
				OptionalDiagnosticStripPngPath, CamLoc, CamRot, 28.0f, nullptr, FMath::Clamp(Resolution, 128, 1024));
			if (!Stamp.DiagnosticStripPngPath.IsEmpty())
			{
				Report.DiagnosticStripPngPath = Stamp.DiagnosticStripPngPath;
			}
		}

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — FaceBodyPoseDrift] %s | Attached=%s CopyPoseParent=%s RigLogic=%s | RefHeadDelta=%.2fmm (%.2fdeg) MaxSharedRef=%.2fmm (%s) | LiveHeadShift=%.2fmm (%.2fdeg) NeckShear=%.2fmm RbfDriverRot=%.2fdeg | Failures=[%s]"),
			Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
			Report.bFaceAttachedToBody ? TEXT("YES") : TEXT("NO"),
			Report.bFaceRunsCopyPoseFromParent ? TEXT("YES") : TEXT("NO"),
			Report.bFaceRunsRigLogic ? TEXT("YES") : TEXT("NO"),
			Report.RefSkeletonHeadDeltaMm,
			Report.RefSkeletonHeadRotDeltaDeg,
			Report.MaxSharedRefBoneDeltaMm,
			Report.WorstSharedRefBoneName.IsEmpty() ? TEXT("none") : *Report.WorstSharedRefBoneName,
			Report.LiveHeadShiftFromDnaRefMm,
			Report.LiveHeadRotShiftFromDnaRefDeg,
			Report.LiveNeckShearMm,
			Report.MaxRbfDriverNeutralRotDeltaDeg,
			*FString::Join(Report.FailureCodes, TEXT(", ")));

		return Report;
	}

	FMetaHumanWholeRigHeadPoseFixReport AutoFixMetaHumanWholeRigHeadPose(
		USkeletalMeshComponent* BodyComponent,
		USkeletalMeshComponent* FaceComponent,
		bool bClearCopyPoseMainAnimBp,
		bool bReinitFaceAnimation)
	{
		FMetaHumanWholeRigHeadPoseFixReport Report;
		if (!BodyComponent || !FaceComponent || !FaceComponent->GetSkeletalMeshAsset())
		{
			Report.bSuccess = false;
			Report.SummaryLog = TEXT("[AgentDataOptics — WholeRigHeadPoseFix] FAIL: BodyComponent, FaceComponent, or Face SkeletalMesh is null.");
			return Report;
		}

		const FMetaHumanFaceBodyPoseDriftReport Before = AuditMetaHumanFaceBodyPoseDrift(BodyComponent, FaceComponent);
		Report.BeforeHeadShiftMm = Before.LiveHeadShiftFromDnaRefMm;
		Report.BeforeNeckShearMm = Before.LiveNeckShearMm;

		// 1. Detach / re-parent FaceComponent off BodyComponent (and walk up past any USkeletalMeshComponent
		//    ancestors since CopyPoseFromMesh(bUseAttachedParent=true) binds to the first USkeletalMeshComponent ancestor!).
		bool bOrphanedRootWarning = false;
		const bool bWasAttachedToBody = FaceComponent->IsAttachedTo(BodyComponent);
		if (bWasAttachedToBody)
		{
			FaceComponent->Modify();
			const FTransform BodyWorldTransform = BodyComponent->GetComponentTransform();
			USceneComponent* SafeParent = BodyComponent->GetAttachParent();
			FName SafeSocket = BodyComponent->GetAttachSocketName();
			while (SafeParent && SafeParent->IsA<USkeletalMeshComponent>())
			{
				SafeSocket = SafeParent->GetAttachSocketName();
				SafeParent = SafeParent->GetAttachParent();
			}
			if (SafeParent)
			{
				FaceComponent->AttachToComponent(SafeParent, FAttachmentTransformRules::KeepWorldTransform, SafeSocket);
			}
			else
			{
				FaceComponent->DetachFromComponent(FDetachmentTransformRules::KeepWorldTransform);
				bOrphanedRootWarning = true;
			}
			FaceComponent->SetWorldTransform(BodyWorldTransform);
			FaceComponent->UpdateComponentToWorld();
			FaceComponent->MarkRenderTransformDirty();
			Report.bDetachedFaceFromBody = true;
		}

		// 2. Clear main AnimBP if it actively runs CopyPoseFromMesh targeting Body, and clear any explicit
		//    SourceMeshComponent == BodyComponent reference inside PostProcessInstance so Step 3 doesn't re-copy Body.
		if (bClearCopyPoseMainAnimBp &&
			FaceComponent->GetAnimationMode() == EAnimationMode::AnimationBlueprint &&
			FaceComponent->bEnableAnimation && FaceComponent->AnimClass != nullptr)
		{
			bool bHasCopyPose = false;
			bool bTargetsBody = false;
			bool bHasRigLogic = false;
			PoseIntegrityDetail::InspectAnimClassForCopyPoseAndRigLogic(
				FaceComponent->AnimClass, FaceComponent->GetAnimInstance(),
				BodyComponent, bWasAttachedToBody,
				bHasCopyPose, bTargetsBody, bHasRigLogic);
			if (bTargetsBody)
			{
				FaceComponent->Modify();
				FaceComponent->SetAnimInstanceClass(nullptr);
				Report.bClearedCopyPoseMainAnimBp = true;
			}
		}
		if (UAnimInstance* PostInst = FaceComponent->GetPostProcessInstance())
		{
			if (PoseIntegrityDetail::ClearExplicitCopyPoseBodySourceOnInstance(PostInst, BodyComponent))
			{
				Report.bClearedCopyPoseMainAnimBp = true;
			}
		}

		// 3. Re-initialize Face animation & snap ComponentSpaceTransforms cleanly to Face DNA RefPose
		//    ONLY when no active AnimInstance/PostProcessInstance produced valid bone transforms (avoiding
		//    clobbering live RigLogic PostProcessInstance or AnimationSingleNode facial playback).
		TWeakObjectPtr<USkeletalMeshComponent> WeakBody(BodyComponent);
		TWeakObjectPtr<USkeletalMeshComponent> WeakFace(FaceComponent);
		if (bReinitFaceAnimation)
		{
			if (FaceComponent->bEnableAnimation)
			{
				FSkeletalAuditGuardOptions FaceReinitOpts;
				FaceReinitOpts.bEnableEditorAnimation = true;
				FaceReinitOpts.bSuppressNotifies = true;
				FaceReinitOpts.bDisableURO = true;
				FaceReinitOpts.bUnpauseAnims = true;
				FaceReinitOpts.bForceAlwaysTickPose = false;
				FaceReinitOpts.bForceEnableAnimation = false;
				FScopedSkeletalAuditGuard FaceReinitGuard(FaceComponent, FaceReinitOpts);

				FaceComponent->InitAnim(/*bForceReinit=*/true);
				if (!WeakFace.IsValid())
				{
					Report.bSuccess = false;
					Report.SummaryLog = TEXT("[AgentDataOptics — WholeRigHeadPoseFix] FAIL: FaceComponent became invalid during InitAnim.");
					return Report;
				}
				if (UAnimInstance* ReinitPostInst = FaceComponent->GetPostProcessInstance())
				{
					PoseIntegrityDetail::ClearExplicitCopyPoseBodySourceOnInstance(ReinitPostInst, WeakBody.Get());
				}
				// TickAnimation(0) directly invokes PreUpdate() bypassing URO skip (SkeletalMeshComponent.cpp:1918-1942),
				// clearing FAnimNode_CopyPoseFromMesh's cached CurrentlyUsedMesh / SourceMeshTransformArray before
				// RefreshBoneTransforms() evaluates the graph.
				FaceComponent->TickAnimation(0.0f, /*bNeedsValidRootMotion=*/false);
				if (!WeakFace.IsValid())
				{
					Report.bSuccess = false;
					Report.SummaryLog = TEXT("[AgentDataOptics — WholeRigHeadPoseFix] FAIL: FaceComponent became invalid during TickAnimation.");
					return Report;
				}
				FaceComponent->RefreshBoneTransforms();
				if (!WeakFace.IsValid())
				{
					Report.bSuccess = false;
					Report.SummaryLog = TEXT("[AgentDataOptics — WholeRigHeadPoseFix] FAIL: FaceComponent became invalid during RefreshBoneTransforms.");
					return Report;
				}
				FinalizeBoneTransformsAndRefreshFollowers(FaceComponent, /*bMarkRenderDirty=*/true);
				if (!WeakFace.IsValid())
				{
					Report.bSuccess = false;
					Report.SummaryLog = TEXT("[AgentDataOptics — WholeRigHeadPoseFix] FAIL: FaceComponent became invalid during FinalizeBoneTransform.");
					return Report;
				}
			}

			const bool bHasActiveEvaluator = FaceComponent->bEnableAnimation &&
				(FaceComponent->GetAnimInstance() != nullptr || FaceComponent->GetPostProcessInstance() != nullptr);
			const bool bHasValidOwnTransforms = PoseIntegrityDetail::FSkinnedMeshProtectedAccessor::ReadOwnHasValidBoneTransform(FaceComponent);
			if (!bHasActiveEvaluator || !bHasValidOwnTransforms)
			{
				TArray<FTransform> FaceRefCS;
				PoseIntegrityDetail::ComputeRefSkeletonComponentSpace(FaceComponent->GetSkeletalMeshAsset()->GetRefSkeleton(), FaceRefCS);
				PoseIntegrityDetail::WriteComponentSpaceTransformsAndFinalize(FaceComponent, FaceRefCS);
			}
			Report.bReinitializedFaceAnim = true;
		}

		if (!WeakBody.IsValid() || !WeakFace.IsValid())
		{
			Report.bSuccess = false;
			Report.SummaryLog = TEXT("[AgentDataOptics — WholeRigHeadPoseFix] FAIL: BodyComponent or FaceComponent became invalid during fix.");
			return Report;
		}
		const FMetaHumanFaceBodyPoseDriftReport After = AuditMetaHumanFaceBodyPoseDrift(WeakBody.Get(), WeakFace.Get());
		Report.AfterHeadShiftMm = After.LiveHeadShiftFromDnaRefMm;
		Report.AfterNeckShearMm = After.LiveNeckShearMm;
		Report.bSuccess = After.bPassed;

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — WholeRigHeadPoseFix] %s | Detached=%s ClearedCopyPose=%s ReinitFace=%s | HeadShift: %.2fmm->%.2fmm | NeckShear: %.2fmm->%.2fmm | AfterFailures=[%s]%s"),
			Report.bSuccess ? TEXT("SUCCESS") : TEXT("PARTIAL_OR_FAILED"),
			Report.bDetachedFaceFromBody ? TEXT("YES") : TEXT("NO"),
			Report.bClearedCopyPoseMainAnimBp ? TEXT("YES") : TEXT("NO"),
			Report.bReinitializedFaceAnim ? TEXT("YES") : TEXT("NO"),
			Report.BeforeHeadShiftMm,
			Report.AfterHeadShiftMm,
			Report.BeforeNeckShearMm,
			Report.AfterNeckShearMm,
			*FString::Join(After.FailureCodes, TEXT(", ")),
			bOrphanedRootWarning ? TEXT(" [Note: BodyComponent is Actor root; consider adding a non-skeletal USceneComponent root]") : TEXT(""));

		return Report;
	}

	FUafMetaHumanEditorPoseReport AuditUafMetaHumanEditorPose(
		AActor* TargetActor,
		float MaxAllowedFaceDriftMm,
		float MaxAllowedHeadNeckDesyncMm)
	{
		FUafMetaHumanEditorPoseReport Report;
		Report.bUsedHardwareRhi = (!GUsingNullRHI && GDynamicRHI != nullptr && FApp::CanEverRender());

		if (!TargetActor)
		{
			Report.bPassed = false;
			Report.FailureCodes.AddUnique(TEXT("UAF_METAHUMAN_INVALID_ACTOR"));
			Report.SummaryLog = TEXT("[AgentDataOptics — UafEditorPose] FAIL: TargetActor is null.");
			return Report;
		}

		Report.ActorName = TargetActor->GetName();

		USkeletalMeshComponent* BodyComp = nullptr;
		USkeletalMeshComponent* FaceComp = nullptr;
		UActorComponent* UafComp = nullptr;
		TArray<UActorComponent*> AllUafComps;
		PoseIntegrityDetail::DiscoverMetaHumanComponents(TargetActor, BodyComp, FaceComp, UafComp, &AllUafComps);

		if (!FaceComp && !BodyComp)
		{
			Report.bPassed = false;
			Report.FailureCodes.AddUnique(TEXT("UAF_METAHUMAN_INVALID_ACTOR"));
			Report.SummaryLog = FString::Printf(
				TEXT("[AgentDataOptics — UafEditorPose] FAIL: Actor '%s' has no SkeletalMeshComponents."), *Report.ActorName);
			return Report;
		}

		Report.BodyComponentName = BodyComp ? BodyComp->GetName() : TEXT("None");
		Report.FaceComponentName = FaceComp ? FaceComp->GetName() : TEXT("None");
		Report.bHasUafComponent = (UafComp != nullptr);
		Report.UafComponentName = UafComp ? FString::Printf(TEXT("%s (%s)"), *UafComp->GetName(), *UafComp->GetClass()->GetName()) : TEXT("None");

		USkeletalMesh* FaceMesh = FaceComp ? FaceComp->GetSkeletalMeshAsset() : nullptr;
		USkeletalMesh* BodyMesh = BodyComp ? BodyComp->GetSkeletalMeshAsset() : nullptr;

		if (FaceComp)
		{
			Report.bFaceEnableAnimation = (FaceComp->bEnableAnimation != 0);
			Report.bFaceHasValidBoneTransform = PoseIntegrityDetail::FSkinnedMeshProtectedAccessor::ReadHasValidBoneTransform(FaceComp);
			if (!Report.bFaceHasValidBoneTransform)
			{
				Report.FailureCodes.AddUnique(TEXT("UAF_FACE_INVALID_BONE_TRANSFORM_FLAG"));
				Report.DiagnosticNotes.Add(TEXT("Face->bHasValidBoneTransform is false (bone buffers never finalized)."));
			}
		}

		if (BodyComp)
		{
			Report.bBodyHasValidBoneTransform = PoseIntegrityDetail::FSkinnedMeshProtectedAccessor::ReadHasValidBoneTransform(BodyComp);
			if (!Report.bBodyHasValidBoneTransform)
			{
				Report.DiagnosticNotes.Add(TEXT("Body->bHasValidBoneTransform is false."));
				if (!FaceComp)
				{
					Report.FailureCodes.AddUnique(TEXT("UAF_BODY_INVALID_BONE_TRANSFORM_FLAG"));
				}
			}
		}

		if (FaceMesh)
		{
			Report.bFaceHasLegacyPostProcessAnimBp = (FaceMesh->GetPostProcessAnimBlueprint() != nullptr);
			if (const TArray<UAssetUserData*>* UserDataArr = FaceMesh->GetAssetUserDataArray())
			{
				for (const UAssetUserData* UD : *UserDataArr)
				{
					if (UD && UD->GetClass() && UD->GetClass()->GetName().Contains(TEXT("PostProcessAnimation")))
					{
						Report.bFaceHasUafPostProcessUserData = true;
						break;
					}
				}
			}
		}

		// Measure neutral Face pose drift relative to Face DNA RefSkeleton (skipping unevaluated LOD bones!)
		if (FaceComp && FaceMesh)
		{
			const FReferenceSkeleton& FaceRef = FaceMesh->GetRefSkeleton();
			TArray<FTransform> FaceRefCS;
			PoseIntegrityDetail::ComputeRefSkeletonComponentSpace(FaceRef, FaceRefCS);
			TArray<FTransform> FaceLiveCS;
			TBitArray<> FaceEvalMask;
			PoseIntegrityDetail::ResolveComponentSpaceTransforms(FaceComp, FaceLiveCS, FaceEvalMask);

			if (FaceLiveCS.Num() != FaceRefCS.Num() || FaceLiveCS.IsEmpty())
			{
				Report.FaceNeutralMaxDriftMm = 9999.0f;
				Report.FailureCodes.AddUnique(TEXT("UAF_METAHUMAN_FACE_EDITOR_POSE_DEFORMED"));
				Report.DiagnosticNotes.Add(FString::Printf(TEXT("Face ComponentSpaceTransforms count mismatch (live=%d, ref=%d)."), FaceLiveCS.Num(), FaceRefCS.Num()));
			}
			else
			{
				auto IsEvaluated = [&FaceEvalMask](int32 Idx) -> bool
				{
					return !FaceEvalMask.IsValidIndex(Idx) || FaceEvalMask[Idx];
				};
				const int32 FaceHeadIdx = FaceRef.FindBoneIndex(FName(TEXT("head")));
				const bool bHasHead = (FaceHeadIdx != INDEX_NONE && FaceLiveCS.IsValidIndex(FaceHeadIdx) && FaceRefCS.IsValidIndex(FaceHeadIdx) && IsEvaluated(FaceHeadIdx));
				bool bCheckedAnyDescendant = false;
				bool bFoundNonFinite = false;

				for (int32 i = 0; i < FaceRefCS.Num(); ++i)
				{
					if (!IsEvaluated(i)) continue;
					if (!PoseIntegrityDetail::IsFiniteTransform(FaceLiveCS[i]))
					{
						bFoundNonFinite = true;
						Report.FaceNeutralMaxDriftMm = 9999.0f;
						break;
					}
					const FName BName = FaceRef.GetBoneName(i);
					const bool bIsHeadDesc = bHasHead && PoseIntegrityDetail::IsBoneDescendantOf(FaceRef, i, FaceHeadIdx);
					const bool bIsFacialOrHeadChild = PoseIntegrityDetail::IsFacialBoneName(BName) || bIsHeadDesc;

					if (bIsFacialOrHeadChild)
					{
						int32 AnchorIdx = bIsHeadDesc ? FaceHeadIdx : INDEX_NONE;
						if (AnchorIdx == INDEX_NONE)
						{
							int32 CurParent = FaceRef.GetParentIndex(i);
							int32 DepthGuard = 0;
							while (CurParent != INDEX_NONE && DepthGuard++ < 64)
							{
								if (!PoseIntegrityDetail::IsFacialBoneName(FaceRef.GetBoneName(CurParent)))
								{
									AnchorIdx = CurParent;
									break;
								}
								CurParent = FaceRef.GetParentIndex(CurParent);
							}
							if (AnchorIdx == INDEX_NONE && bHasHead)
							{
								AnchorIdx = FaceHeadIdx;
							}
						}
						if (AnchorIdx != INDEX_NONE && FaceLiveCS.IsValidIndex(AnchorIdx) && FaceRefCS.IsValidIndex(AnchorIdx) && IsEvaluated(AnchorIdx))
						{
							if (!PoseIntegrityDetail::IsFiniteTransform(FaceLiveCS[AnchorIdx]))
							{
								bFoundNonFinite = true;
								Report.FaceNeutralMaxDriftMm = 9999.0f;
								break;
							}
							bCheckedAnyDescendant = true;
							const FVector LiveRel = FaceLiveCS[i].GetRelativeTransform(FaceLiveCS[AnchorIdx]).GetLocation();
							const FVector RefRel = FaceRefCS[i].GetRelativeTransform(FaceRefCS[AnchorIdx]).GetLocation();
							const float DriftMm = static_cast<float>(FVector::Distance(LiveRel, RefRel) * 10.0);
							if (!FMath::IsFinite(DriftMm))
							{
								bFoundNonFinite = true;
								Report.FaceNeutralMaxDriftMm = 9999.0f;
								break;
							}
							Report.FaceNeutralMaxDriftMm = FMath::Max(Report.FaceNeutralMaxDriftMm, DriftMm);
						}
					}
					else if (!BodyComp)
					{
						const float DriftMm = static_cast<float>(FVector::Distance(FaceLiveCS[i].GetLocation(), FaceRefCS[i].GetLocation()) * 10.0);
						if (!FMath::IsFinite(DriftMm))
						{
							bFoundNonFinite = true;
							Report.FaceNeutralMaxDriftMm = 9999.0f;
							break;
						}
						Report.FaceNeutralMaxDriftMm = FMath::Max(Report.FaceNeutralMaxDriftMm, DriftMm);
					}
				}

				// If Face has a head bone but no FACIAL_* children, also validate head vs its direct parent rotation-invariantly
				if (!bFoundNonFinite && bHasHead && !bCheckedAnyDescendant && BodyComp != nullptr)
				{
					const int32 NeckIdx = FaceRef.GetParentIndex(FaceHeadIdx);
					if (NeckIdx != INDEX_NONE && FaceLiveCS.IsValidIndex(NeckIdx) && IsEvaluated(NeckIdx))
					{
						if (!PoseIntegrityDetail::IsFiniteTransform(FaceLiveCS[FaceHeadIdx]) ||
							!PoseIntegrityDetail::IsFiniteTransform(FaceLiveCS[NeckIdx]))
						{
							bFoundNonFinite = true;
							Report.FaceNeutralMaxDriftMm = 9999.0f;
						}
						else
						{
							const FVector LiveRel = FaceLiveCS[FaceHeadIdx].GetRelativeTransform(FaceLiveCS[NeckIdx]).GetLocation();
							const FVector RefRel = FaceRefCS[FaceHeadIdx].GetRelativeTransform(FaceRefCS[NeckIdx]).GetLocation();
							const float DriftMm = static_cast<float>(FVector::Distance(LiveRel, RefRel) * 10.0);
							Report.FaceNeutralMaxDriftMm = FMath::Max(Report.FaceNeutralMaxDriftMm, FMath::IsFinite(DriftMm) ? DriftMm : 9999.0f);
						}
					}
				}

				if (bFoundNonFinite || Report.FaceNeutralMaxDriftMm > MaxAllowedFaceDriftMm)
				{
					Report.FailureCodes.AddUnique(TEXT("UAF_METAHUMAN_FACE_EDITOR_POSE_DEFORMED"));
				}
			}
		}

		// Measure Body <-> Face head/neck world desync (respecting EvaluatedMask so unevaluated LOD bones don't false-fail)
		if (BodyComp && BodyMesh && FaceComp && FaceMesh)
		{
			const FReferenceSkeleton& BodyRef = BodyMesh->GetRefSkeleton();
			const FReferenceSkeleton& FaceRef = FaceMesh->GetRefSkeleton();
			TArray<FTransform> BodyLiveCS;
			TArray<FTransform> FaceLiveCS;
			TBitArray<> BodyEvalMask;
			TBitArray<> FaceEvalMask;
			PoseIntegrityDetail::ResolveComponentSpaceTransforms(BodyComp, BodyLiveCS, BodyEvalMask);
			PoseIntegrityDetail::ResolveComponentSpaceTransforms(FaceComp, FaceLiveCS, FaceEvalMask);

			static const TCHAR* SyncBones[] = { TEXT("neck_01"), TEXT("neck_02"), TEXT("head") };
			if (BodyLiveCS.Num() != BodyRef.GetNum() || BodyLiveCS.IsEmpty() ||
				FaceLiveCS.Num() != FaceRef.GetNum() || FaceLiveCS.IsEmpty())
			{
				Report.HeadNeckDesyncMm = 9999.0f;
				Report.FailureCodes.AddUnique(TEXT("UAF_METAHUMAN_BODY_FACE_NECK_DESYNC"));
				Report.DiagnosticNotes.Add(FString::Printf(
					TEXT("Body/Face ComponentSpaceTransforms missing or mismatched for sync check (body=%d/%d, face=%d/%d)."),
					BodyLiveCS.Num(), BodyRef.GetNum(), FaceLiveCS.Num(), FaceRef.GetNum()));
			}
			else
			{
				for (const TCHAR* NameStr : SyncBones)
				{
					const FName BName(NameStr);
					const int32 BIdx = BodyRef.FindBoneIndex(BName);
					const int32 FIdx = FaceRef.FindBoneIndex(BName);
					if (BIdx == INDEX_NONE || FIdx == INDEX_NONE) continue;
					if ((BodyEvalMask.IsValidIndex(BIdx) && !BodyEvalMask[BIdx]) ||
						(FaceEvalMask.IsValidIndex(FIdx) && !FaceEvalMask[FIdx]))
					{
						continue;
					}
					if (!BodyLiveCS.IsValidIndex(BIdx) || !FaceLiveCS.IsValidIndex(FIdx) ||
						!PoseIntegrityDetail::IsFiniteTransform(BodyLiveCS[BIdx]) ||
						!PoseIntegrityDetail::IsFiniteTransform(FaceLiveCS[FIdx]))
					{
						Report.HeadNeckDesyncMm = 9999.0f;
						break;
					}
					const FVector BodyW = BodyComp->GetComponentTransform().TransformPosition(BodyLiveCS[BIdx].GetLocation());
					const FVector FaceW = FaceComp->GetComponentTransform().TransformPosition(FaceLiveCS[FIdx].GetLocation());
					const double DesyncMm = FVector::Distance(BodyW, FaceW) * 10.0;
					Report.HeadNeckDesyncMm = FMath::Max(Report.HeadNeckDesyncMm, FMath::IsFinite(DesyncMm) ? static_cast<float>(DesyncMm) : 9999.0f);
				}

				if (Report.HeadNeckDesyncMm > MaxAllowedHeadNeckDesyncMm)
				{
					Report.FailureCodes.AddUnique(TEXT("UAF_METAHUMAN_BODY_FACE_NECK_DESYNC"));
				}
			}
		}

		// Zero-link reflection scan of ALL UAF/AnimNext components, Blueprint actor mesh variables, & AssetUserData graphs
		PoseIntegrityDetail::FUafReflectionScanState ScanState;
		ScanState.OwnerActor = TargetActor;
		{
			TArray<USkeletalMeshComponent*> OwnerSkels;
			TargetActor->GetComponents<USkeletalMeshComponent>(OwnerSkels);
			ScanState.OwnerSkeletalMeshCompCount = OwnerSkels.Num();
		}
		for (UActorComponent* EachUaf : AllUafComps)
		{
			if (EachUaf)
			{
				PoseIntegrityDetail::ScanObjectForUafIssues(EachUaf, EachUaf->GetName(), 0, ScanState);
			}
		}
		// Also inspect editable Blueprint BodyMesh/FaceMesh object variables directly on TargetActor (without walking world pointers)
		if (AllUafComps.Num() > 0)
		{
			const bool bActorInGame = PoseIntegrityDetail::IsObjectInGameContent(TargetActor);
			for (TFieldIterator<FProperty> It(TargetActor->GetClass()); It; ++It)
			{
				const FProperty* Prop = *It;
				if (!Prop) continue;
				if (PoseIntegrityDetail::IsEditableNonTransientObjectProperty(Prop))
				{
					const FString PName = Prop->GetName();
					if (PName.Contains(TEXT("BodyMesh"), ESearchCase::IgnoreCase) ||
						PName.Contains(TEXT("FaceMesh"), ESearchCase::IgnoreCase) ||
						PName.Contains(TEXT("TargetMesh"), ESearchCase::IgnoreCase))
					{
						PoseIntegrityDetail::ScanSinglePropertyValue(
							Prop, Prop->ContainerPtrToValuePtr<void>(TargetActor),
							FString::Printf(TEXT("%s.%s"), *TargetActor->GetName(), *PName), 0, bActorInGame, false, ScanState);
					}
				}
			}
		}
		if (FaceMesh)
		{
			if (const TArray<UAssetUserData*>* UserDataArr = FaceMesh->GetAssetUserDataArray())
			{
				for (const UAssetUserData* UD : *UserDataArr)
				{
					if (UD && UD->GetClass() && UD->GetClass()->GetName().Contains(TEXT("PostProcessAnimation")))
					{
						PoseIntegrityDetail::ScanObjectForUafIssues(UD, UD->GetName(), 0, ScanState);
					}
				}
			}
		}
		if (BodyMesh)
		{
			if (const TArray<UAssetUserData*>* UserDataArr = BodyMesh->GetAssetUserDataArray())
			{
				for (const UAssetUserData* UD : *UserDataArr)
				{
					if (UD && UD->GetClass() && UD->GetClass()->GetName().Contains(TEXT("PostProcessAnimation")))
					{
						PoseIntegrityDetail::ScanObjectForUafIssues(UD, UD->GetName(), 0, ScanState);
					}
				}
			}
		}

		Report.bHasUnboundEditorMeshVars = ScanState.bFoundUnboundEditorMeshVars;
		Report.bHasStaleOverrideVariablesPath = ScanState.bFoundStaleOverridePath;
		Report.bHasMissingControlRigRefPoseSync = ScanState.bFoundMissingControlRigRefPoseSync;
		for (const FString& Note : ScanState.Notes)
		{
			Report.DiagnosticNotes.AddUnique(Note);
		}

		if (Report.bHasUnboundEditorMeshVars)
		{
			Report.FailureCodes.AddUnique(TEXT("UAF_METAHUMAN_UNBOUND_EDITOR_MESH_VARS"));
		}
		if (Report.bHasStaleOverrideVariablesPath)
		{
			Report.FailureCodes.AddUnique(TEXT("UAF_METAHUMAN_STALE_OVERRIDE_VARIABLES_PATH"));
		}
		if (Report.bHasMissingControlRigRefPoseSync)
		{
			Report.FailureCodes.AddUnique(TEXT("UAF_CONTROLRIG_MISSING_REFPOSE_SYNC"));
		}

		Report.bPassed = Report.FailureCodes.IsEmpty();
		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — UafEditorPose] %s (%s) | UAF=%s FaceAnim=%s FaceValidBone=%s BodyValidBone=%s | FaceDrift=%.2fmm HeadNeckDesync=%.2fmm | Failures=[%s]"),
			*Report.ActorName,
			Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
			Report.bHasUafComponent ? *Report.UafComponentName : TEXT("None"),
			Report.bFaceEnableAnimation ? TEXT("YES") : TEXT("NO"),
			Report.bFaceHasValidBoneTransform ? TEXT("YES") : TEXT("NO"),
			Report.bBodyHasValidBoneTransform ? TEXT("YES") : TEXT("NO"),
			Report.FaceNeutralMaxDriftMm,
			Report.HeadNeckDesyncMm,
			*FString::Join(Report.FailureCodes, TEXT(", ")));

		return Report;
	}

	FUafMetaHumanEditorPoseFixReport AutoFixUafMetaHumanEditorPose(
		AActor* TargetActor,
		bool bAlignFaceStructuralBonesToBody,
		bool bTryBindUafMeshVariables)
	{
		FUafMetaHumanEditorPoseFixReport Report;
		if (!TargetActor)
		{
			Report.bSuccess = false;
			Report.SummaryLog = TEXT("[AgentDataOptics — UafEditorPoseFix] FAIL: TargetActor is null.");
			return Report;
		}

		const FUafMetaHumanEditorPoseReport Before = AuditUafMetaHumanEditorPose(TargetActor);
		Report.BeforeFaceNeutralMaxDriftMm = Before.FaceNeutralMaxDriftMm;
		Report.BeforeHeadNeckDesyncMm = Before.HeadNeckDesyncMm;

		USkeletalMeshComponent* BodyComp = nullptr;
		USkeletalMeshComponent* FaceComp = nullptr;
		UActorComponent* UafComp = nullptr;
		TArray<UActorComponent*> AllUafComps;
		PoseIntegrityDetail::DiscoverMetaHumanComponents(TargetActor, BodyComp, FaceComp, UafComp, &AllUafComps);
		TWeakObjectPtr<AActor> WeakTargetActor(TargetActor);
		TWeakObjectPtr<USkeletalMeshComponent> WeakBodyComp(BodyComp);
		TWeakObjectPtr<USkeletalMeshComponent> WeakFaceComp(FaceComp);

		// 1. Safe reflection variable binding across ALL UAF/AnimNext components BEFORE finalizing Body/Face transforms:
		//    UUAFComponent::OnRegister() invokes SystemReference.RunInitialTickInEditor() (AnimNextComponent.cpp:49-65),
		//    which overwrites Body/Face ComponentSpaceTransforms — so ReregisterComponent() MUST run first!
		if (bTryBindUafMeshVariables && AllUafComps.Num() > 0)
		{
			auto IsMutableUserOrTransientObj = [](const UObject* Obj) -> bool
			{
				if (!Obj) return false;
				const UPackage* Pkg = Obj->GetOutermost();
				if (!Pkg) return false;
				if (Pkg == GetTransientPackage()) return true;
				const FString PkgName = Pkg->GetName();
				return PkgName.StartsWith(TEXT("/Game/")) || PkgName.StartsWith(TEXT("/Temp/"));
			};

			auto TryBindBagMeshVars = [&](FInstancedPropertyBag* Bag, UObject* OwnerObj) -> bool
			{
				if (!Bag || !Bag->IsValid() || !IsMutableUserOrTransientObj(OwnerObj)) return false;
				const UPropertyBag* BagStruct = Bag->GetPropertyBagStruct();
				if (!BagStruct) return false;
				// Package-compatibility safety: NEVER write scene/level USkeletalMeshComponent* pointers into a
				// separate /Game/ asset package (fatal package save error & shared-asset corruption), and NEVER
				// write transient USkeletalMesh* pointers into a persisted /Game/ asset package!
				const bool bOwnerInActorPackage = (OwnerObj && TargetActor && OwnerObj->GetOutermost() == TargetActor->GetOutermost());
				const bool bOwnerInPersistentAssetPkg = (OwnerObj && OwnerObj->GetOutermost() != GetTransientPackage() && !bOwnerInActorPackage);
				bool bBoundAny = false;
				for (const FPropertyBagPropertyDesc& Desc : BagStruct->GetPropertyDescs())
				{
					if (!Desc.ContainerTypes.IsEmpty()) continue;
					if (Desc.ValueType != EPropertyBagPropertyType::Object || !Desc.ValueTypeObject) continue;
					const UClass* PropClass = Cast<UClass>(Desc.ValueTypeObject.Get());
					if (!PropClass) continue;
					const bool bIsSkinnedCompProp = PropClass->IsChildOf(USkinnedMeshComponent::StaticClass());
					const bool bIsSkinnedAssetProp = PropClass->IsChildOf(USkinnedAsset::StaticClass());
					if (!bIsSkinnedCompProp && !bIsSkinnedAssetProp) continue;
					if (bIsSkinnedCompProp && !bOwnerInActorPackage) continue;

					TValueOrError<UObject*, EPropertyBagResult> CurVal = Bag->GetValueObject(Desc.Name);
					if (CurVal.HasValue() && CurVal.GetValue() != nullptr) continue;

					const FString PName = Desc.Name.ToString();
					UObject* Candidate = nullptr;
					USkeletalMeshComponent* LiveBody = WeakBodyComp.Get();
					USkeletalMeshComponent* LiveFace = WeakFaceComp.Get();
					if (PName.Contains(TEXT("Body"), ESearchCase::IgnoreCase) && IsValid(LiveBody))
					{
						if (bIsSkinnedCompProp && LiveBody->IsA(PropClass)) Candidate = LiveBody;
						else if (bIsSkinnedAssetProp && LiveBody->GetSkeletalMeshAsset() && LiveBody->GetSkeletalMeshAsset()->IsA(PropClass)) Candidate = LiveBody->GetSkeletalMeshAsset();
					}
					else if ((PName.Contains(TEXT("Face"), ESearchCase::IgnoreCase) || PName.Contains(TEXT("Head"), ESearchCase::IgnoreCase)) && IsValid(LiveFace))
					{
						if (bIsSkinnedCompProp && LiveFace->IsA(PropClass)) Candidate = LiveFace;
						else if (bIsSkinnedAssetProp && LiveFace->GetSkeletalMeshAsset() && LiveFace->GetSkeletalMeshAsset()->IsA(PropClass)) Candidate = LiveFace->GetSkeletalMeshAsset();
					}
					if (Candidate && bIsSkinnedAssetProp && bOwnerInPersistentAssetPkg && Candidate->GetOutermost() == GetTransientPackage())
					{
						Candidate = nullptr;
					}
					if (Candidate)
					{
						if (OwnerObj) OwnerObj->Modify();
						if (Bag->SetValueObject(Desc, Candidate) == EPropertyBagResult::Success)
						{
							bBoundAny = true;
						}
					}
				}
				return bBoundAny;
			};

			TSet<const UObject*> BindVisitedObjs;
			auto WalkAndBindUafStruct = [&](const UStruct* Struct, void* ContainerPtr, UObject* OwnerObj, int32 Depth, auto&& SelfStructRef, auto&& SelfObjRef) -> void
			{
				if (!Struct || !ContainerPtr || Depth > 6 || BindVisitedObjs.Num() >= 256) return;
				for (TFieldIterator<FProperty> It(Struct); It; ++It)
				{
					FProperty* Prop = *It;
					if (!Prop) continue;
					void* ValPtr = Prop->ContainerPtrToValuePtr<void>(ContainerPtr);

					if (FStructProperty* StructProp = CastField<FStructProperty>(Prop))
					{
						if (StructProp->Struct == FInstancedPropertyBag::StaticStruct())
						{
							FInstancedPropertyBag* Bag = static_cast<FInstancedPropertyBag*>(ValPtr);
							if (TryBindBagMeshVars(Bag, OwnerObj))
							{
								Report.bBoundUafVariables = true;
							}
						}
						else if (StructProp->Struct &&
							(StructProp->Struct == FInstancedStruct::StaticStruct() ||
							 StructProp->Struct->IsChildOf(FInstancedStruct::StaticStruct()) ||
							 StructProp->Struct->GetName().Equals(TEXT("InstancedStruct"), ESearchCase::IgnoreCase)))
						{
							// Unwrap TInstancedStruct<...> (e.g. UUAFComponent::AssetData -> FUAFSystemFactoryAsset_System -> System)
							FInstancedStruct* InstStruct = static_cast<FInstancedStruct*>(ValPtr);
							if (InstStruct && InstStruct->IsValid() && InstStruct->GetScriptStruct() && InstStruct->GetMutableMemory())
							{
								SelfStructRef(InstStruct->GetScriptStruct(), InstStruct->GetMutableMemory(), OwnerObj, Depth + 1, SelfStructRef, SelfObjRef);
							}
						}
						else if (StructProp->Struct && StructProp->Struct != FComponentReference::StaticStruct() &&
							StructProp->Struct != TBaseStructure<FSoftObjectPath>::Get())
						{
							SelfStructRef(StructProp->Struct, ValPtr, OwnerObj, Depth + 1, SelfStructRef, SelfObjRef);
						}
					}
					else if (FArrayProperty* ArrProp = CastField<FArrayProperty>(Prop))
					{
						FScriptArrayHelper ArrHelper(ArrProp, ValPtr);
						const int32 MaxElems = FMath::Min(ArrHelper.Num(), 128);
						if (FStructProperty* ElemStructProp = CastField<FStructProperty>(ArrProp->Inner))
						{
							for (int32 eIdx = 0; eIdx < MaxElems; ++eIdx)
							{
								void* ElemPtr = ArrHelper.GetRawPtr(eIdx);
								if (ElemStructProp->Struct == FInstancedPropertyBag::StaticStruct())
								{
									if (TryBindBagMeshVars(static_cast<FInstancedPropertyBag*>(ElemPtr), OwnerObj))
									{
										Report.bBoundUafVariables = true;
									}
								}
								else if (ElemStructProp->Struct &&
									(ElemStructProp->Struct == FInstancedStruct::StaticStruct() ||
									 ElemStructProp->Struct->IsChildOf(FInstancedStruct::StaticStruct())))
								{
									FInstancedStruct* InstStruct = static_cast<FInstancedStruct*>(ElemPtr);
									if (InstStruct && InstStruct->IsValid() && InstStruct->GetScriptStruct() && InstStruct->GetMutableMemory())
									{
										SelfStructRef(InstStruct->GetScriptStruct(), InstStruct->GetMutableMemory(), OwnerObj, Depth + 1, SelfStructRef, SelfObjRef);
									}
								}
								else if (ElemStructProp->Struct && ElemStructProp->Struct != FComponentReference::StaticStruct() &&
									ElemStructProp->Struct != TBaseStructure<FSoftObjectPath>::Get())
								{
									SelfStructRef(ElemStructProp->Struct, ElemPtr, OwnerObj, Depth + 1, SelfStructRef, SelfObjRef);
								}
							}
						}
						else if (FObjectPropertyBase* ElemObjProp = CastField<FObjectPropertyBase>(ArrProp->Inner))
						{
							if (CastField<FClassProperty>(ArrProp->Inner) == nullptr)
							{
								for (int32 eIdx = 0; eIdx < MaxElems; ++eIdx)
								{
									UObject* SubObj = ElemObjProp->GetObjectPropertyValue(ArrHelper.GetRawPtr(eIdx));
									if (SubObj && !SubObj->IsA<UClass>() && IsMutableUserOrTransientObj(SubObj))
									{
										const FString SubCls = SubObj->GetClass() ? SubObj->GetClass()->GetName() : FString();
										if (SubCls.Contains(TEXT("UAF"), ESearchCase::IgnoreCase) ||
											SubCls.Contains(TEXT("AnimNext"), ESearchCase::IgnoreCase))
										{
											SelfObjRef(SubObj, Depth + 1, SelfStructRef, SelfObjRef);
										}
									}
								}
							}
						}
					}
					else if (FObjectPropertyBase* ObjProp = CastField<FObjectPropertyBase>(Prop))
					{
						if (CastField<FClassProperty>(Prop) != nullptr) continue;
						UObject* SubObj = ObjProp->GetObjectPropertyValue(ValPtr);
						if (SubObj && !SubObj->IsA<UClass>() && IsMutableUserOrTransientObj(SubObj))
						{
							const FString SubCls = SubObj->GetClass() ? SubObj->GetClass()->GetName() : FString();
							if (SubCls.Contains(TEXT("UAF"), ESearchCase::IgnoreCase) ||
								SubCls.Contains(TEXT("AnimNext"), ESearchCase::IgnoreCase))
							{
								SelfObjRef(SubObj, Depth + 1, SelfStructRef, SelfObjRef);
							}
						}
					}
				}
			};
			auto WalkAndBindUafObject = [&](UObject* Obj, int32 Depth, auto&& SelfStructRef, auto&& SelfObjRef) -> void
			{
				if (!Obj || Depth > 6 || BindVisitedObjs.Num() >= 256 || BindVisitedObjs.Contains(Obj)) return;
				BindVisitedObjs.Add(Obj);
				SelfStructRef(Obj->GetClass(), Obj, Obj, Depth, SelfStructRef, SelfObjRef);
			};

			TArray<TWeakObjectPtr<UActorComponent>> WeakUafComps;
			WeakUafComps.Reserve(AllUafComps.Num());
			for (UActorComponent* EachUaf : AllUafComps)
			{
				WeakUafComps.Add(EachUaf);
			}

			for (const TWeakObjectPtr<UActorComponent>& WeakEachUaf : WeakUafComps)
			{
				UActorComponent* EachUaf = WeakEachUaf.Get();
				if (!IsValid(EachUaf) || !WeakTargetActor.IsValid()) continue;
				USkeletalMeshComponent* LiveBody = WeakBodyComp.Get();
				USkeletalMeshComponent* LiveFace = WeakFaceComp.Get();
				USkeletalMeshComponent* BoundOutputTargetMeshComp = nullptr;
				for (TFieldIterator<FProperty> It(EachUaf->GetClass()); It; ++It)
				{
					FProperty* Prop = *It;
					if (!Prop) continue;

					if (FObjectProperty* ObjProp = CastField<FObjectProperty>(Prop))
					{
						if (!PoseIntegrityDetail::IsEditableNonTransientObjectProperty(ObjProp) || !ObjProp->PropertyClass) continue;
						if (ObjProp->GetObjectPropertyValue_InContainer(EachUaf) != nullptr) continue;

						const FString PName = ObjProp->GetName();
						const bool bIsSkinnedCompProp = ObjProp->PropertyClass->IsChildOf(USkinnedMeshComponent::StaticClass());
						const bool bIsSkinnedAssetProp = ObjProp->PropertyClass->IsChildOf(USkinnedAsset::StaticClass());
						if (!bIsSkinnedCompProp && !bIsSkinnedAssetProp) continue;

						const bool bHasMeshHint =
							PName.Contains(TEXT("Mesh"), ESearchCase::IgnoreCase) ||
							PName.Contains(TEXT("Skeletal"), ESearchCase::IgnoreCase) ||
							PName.Contains(TEXT("Skinned"), ESearchCase::IgnoreCase) ||
							PName.Equals(TEXT("Body"), ESearchCase::IgnoreCase) ||
							PName.Equals(TEXT("Face"), ESearchCase::IgnoreCase) ||
							PName.Equals(TEXT("Head"), ESearchCase::IgnoreCase);
						if (!bHasMeshHint) continue;

						UObject* Candidate = nullptr;
						if (PName.Contains(TEXT("Body"), ESearchCase::IgnoreCase) && IsValid(LiveBody))
						{
							if (bIsSkinnedCompProp && LiveBody->IsA(ObjProp->PropertyClass)) Candidate = LiveBody;
							else if (bIsSkinnedAssetProp && LiveBody->GetSkeletalMeshAsset() && LiveBody->GetSkeletalMeshAsset()->IsA(ObjProp->PropertyClass)) Candidate = LiveBody->GetSkeletalMeshAsset();
						}
						else if ((PName.Contains(TEXT("Face"), ESearchCase::IgnoreCase) || PName.Contains(TEXT("Head"), ESearchCase::IgnoreCase)) && IsValid(LiveFace))
						{
							if (bIsSkinnedCompProp && LiveFace->IsA(ObjProp->PropertyClass)) Candidate = LiveFace;
							else if (bIsSkinnedAssetProp && LiveFace->GetSkeletalMeshAsset() && LiveFace->GetSkeletalMeshAsset()->IsA(ObjProp->PropertyClass)) Candidate = LiveFace->GetSkeletalMeshAsset();
						}
						if (Candidate)
						{
							EachUaf->Modify();
							ObjProp->SetObjectPropertyValue_InContainer(EachUaf, Candidate);
							Report.bBoundUafVariables = true;
						}
					}
					else if (FStructProperty* StructProp = CastField<FStructProperty>(Prop))
					{
						if (StructProp->Struct == FComponentReference::StaticStruct() &&
							StructProp->GetName().Equals(TEXT("OutputComponent"), ESearchCase::IgnoreCase))
						{
							FComponentReference* CompRef = StructProp->ContainerPtrToValuePtr<FComponentReference>(EachUaf);
							if (CompRef)
							{
								const bool bIsUnset = CompRef->ComponentProperty.IsNone() && CompRef->PathToComponent.IsEmpty() && !CompRef->OverrideComponent.IsValid();
								const UActorComponent* CurResolved = !bIsUnset ? CompRef->GetComponent(TargetActor) : nullptr;
								if (bIsUnset || !Cast<USkeletalMeshComponent>(CurResolved))
								{
									const FString UafName = EachUaf->GetName();
									USkeletalMeshComponent* TargetMeshComp =
										((UafName.Contains(TEXT("Face"), ESearchCase::IgnoreCase) || UafName.Contains(TEXT("Head"), ESearchCase::IgnoreCase)) && IsValid(LiveFace))
										? LiveFace
										: (IsValid(LiveBody) ? LiveBody : LiveFace);
									if (IsValid(TargetMeshComp))
									{
										EachUaf->Modify();
										CompRef->OtherActor.Reset();
										CompRef->OverrideComponent.Reset();
										const FObjectPropertyBase* DirectActorProp = FindFProperty<FObjectPropertyBase>(TargetActor->GetClass(), TargetMeshComp->GetFName());
										if (DirectActorProp && DirectActorProp->GetObjectPropertyValue_InContainer(TargetActor) == TargetMeshComp)
										{
											CompRef->ComponentProperty = TargetMeshComp->GetFName();
											CompRef->PathToComponent.Reset();
										}
										else
										{
											CompRef->ComponentProperty = NAME_None;
											CompRef->PathToComponent = TargetMeshComp->GetPathName(TargetActor);
										}
										BoundOutputTargetMeshComp = TargetMeshComp;
										Report.bBoundUafVariables = true;
									}
								}
							}
						}
					}
				}
				// Recursively bind null BodyMesh/FaceMesh entries BEFORE ReregisterComponent() so RunInitialTickInEditor()
				// sees the bound property bag variables too.
				WalkAndBindUafObject(EachUaf, 0, WalkAndBindUafStruct, WalkAndBindUafObject);

				FObjectPropertyBase* CachedProp = FindFProperty<FObjectPropertyBase>(EachUaf->GetClass(), TEXT("CachedSkeletalMeshComponent"));
				const bool bCachedMissing = (CachedProp != nullptr && CachedProp->GetObjectPropertyValue_InContainer(EachUaf) == nullptr);
				if (BoundOutputTargetMeshComp || bCachedMissing)
				{
					USkeletalMeshComponent* EffectiveTargetMesh = BoundOutputTargetMeshComp;
					if (!EffectiveTargetMesh)
					{
						if (const FStructProperty* OutRefProp = FindFProperty<FStructProperty>(EachUaf->GetClass(), TEXT("OutputComponent"));
							OutRefProp && OutRefProp->Struct == FComponentReference::StaticStruct())
						{
							const FComponentReference* OutRef = OutRefProp->ContainerPtrToValuePtr<FComponentReference>(EachUaf);
							if (OutRef)
							{
								EffectiveTargetMesh = Cast<USkeletalMeshComponent>(OutRef->GetComponent(TargetActor));
							}
						}
						if (!EffectiveTargetMesh)
						{
							const FString UafName = EachUaf->GetName();
							EffectiveTargetMesh = ((UafName.Contains(TEXT("Face"), ESearchCase::IgnoreCase) || UafName.Contains(TEXT("Head"), ESearchCase::IgnoreCase)) && IsValid(LiveFace))
								? LiveFace
								: (IsValid(LiveBody) ? LiveBody : LiveFace);
						}
					}
					if (IsValid(EffectiveTargetMesh))
					{
						TWeakObjectPtr<USkeletalMeshComponent> WeakEffectiveTarget(EffectiveTargetMesh);
						if (EachUaf->IsRegistered())
						{
							EachUaf->ReregisterComponent();
						}
						if (WeakEachUaf.IsValid() && WeakEffectiveTarget.IsValid() &&
							CachedProp && CachedProp->PropertyClass && WeakEffectiveTarget->IsA(CachedProp->PropertyClass))
						{
							if (CachedProp->GetObjectPropertyValue_InContainer(WeakEachUaf.Get()) != WeakEffectiveTarget.Get())
							{
								CachedProp->SetObjectPropertyValue_InContainer(WeakEachUaf.Get(), WeakEffectiveTarget.Get());
								Report.bBoundUafVariables = true;
							}
						}
					}
				}
			}

			// Mirror AuditUafMetaHumanEditorPose's Actor-level scan: also bind null editable BodyMesh/FaceMesh/TargetMesh vars on TargetActor
			if (WeakTargetActor.IsValid())
			{
				USkeletalMeshComponent* LiveBody = WeakBodyComp.Get();
				USkeletalMeshComponent* LiveFace = WeakFaceComp.Get();
				for (TFieldIterator<FProperty> It(TargetActor->GetClass()); It; ++It)
				{
					FObjectProperty* ObjProp = CastField<FObjectProperty>(*It);
					if (!ObjProp || !PoseIntegrityDetail::IsEditableNonTransientObjectProperty(ObjProp) || !ObjProp->PropertyClass) continue;
					if (ObjProp->GetObjectPropertyValue_InContainer(TargetActor) != nullptr) continue;

					const FString PName = ObjProp->GetName();
					const bool bIsBodyVar = PName.Contains(TEXT("BodyMesh"), ESearchCase::IgnoreCase);
					const bool bIsFaceVar = PName.Contains(TEXT("FaceMesh"), ESearchCase::IgnoreCase);
					const bool bIsTargetVar = PName.Contains(TEXT("TargetMesh"), ESearchCase::IgnoreCase);
					if (!bIsBodyVar && !bIsFaceVar && !bIsTargetVar) continue;

					const bool bIsSkinnedCompProp = ObjProp->PropertyClass->IsChildOf(USkinnedMeshComponent::StaticClass());
					const bool bIsSkinnedAssetProp = ObjProp->PropertyClass->IsChildOf(USkinnedAsset::StaticClass());
					if (!bIsSkinnedCompProp && !bIsSkinnedAssetProp) continue;

					USkeletalMeshComponent* ChosenComp = bIsFaceVar
						? LiveFace
						: (IsValid(LiveBody) ? LiveBody : (bIsTargetVar ? LiveFace : nullptr));
					if (!IsValid(ChosenComp)) continue;

					UObject* Candidate = nullptr;
					if (bIsSkinnedCompProp && ChosenComp->IsA(ObjProp->PropertyClass))
					{
						Candidate = ChosenComp;
					}
					else if (bIsSkinnedAssetProp && ChosenComp->GetSkeletalMeshAsset() && ChosenComp->GetSkeletalMeshAsset()->IsA(ObjProp->PropertyClass))
					{
						Candidate = ChosenComp->GetSkeletalMeshAsset();
					}
					if (Candidate)
					{
						TargetActor->Modify();
						ObjProp->SetObjectPropertyValue_InContainer(TargetActor, Candidate);
						Report.bBoundUafVariables = true;
					}
				}
			}
		}

		// Revalidate BodyComp / FaceComp after any UAF ReregisterComponent() calls
		BodyComp = WeakBodyComp.Get();
		FaceComp = WeakFaceComp.Get();
		if (!WeakTargetActor.IsValid())
		{
			Report.bSuccess = false;
			Report.SummaryLog = TEXT("[AgentDataOptics — UafEditorPoseFix] FAIL: TargetActor became invalid during UAF binding.");
			return Report;
		}

		// 2. Ensure Body bone transforms are initialized & finalized AFTER UAF re-registration
		if (IsValid(BodyComp) && BodyComp->GetSkeletalMeshAsset())
		{
			const FReferenceSkeleton& BodyRef = BodyComp->GetSkeletalMeshAsset()->GetRefSkeleton();
			const int32 BodyBoneNum = BodyRef.GetNum();
			TArray<FTransform> BodyRefCS;
			PoseIntegrityDetail::ComputeRefSkeletonComponentSpace(BodyRef, BodyRefCS);
			const bool bBodyRefHasOffsets = PoseIntegrityDetail::HasNonZeroBoneTranslation(BodyRefCS);

			TArray<FTransform> BodyLiveCS;
			const bool bBodyFlagValid = PoseIntegrityDetail::FSkinnedMeshProtectedAccessor::ReadHasValidBoneTransform(BodyComp);
			const bool bBodyResolved = PoseIntegrityDetail::ResolveComponentSpaceTransforms(BodyComp, BodyLiveCS);
			const bool bBodyCollapsedZero = (bBodyRefHasOffsets && bBodyResolved && !PoseIntegrityDetail::HasNonZeroBoneTranslation(BodyLiveCS));

			if (!bBodyFlagValid || !bBodyResolved || BodyLiveCS.Num() != BodyBoneNum || bBodyCollapsedZero)
			{
				bool bDidFinalizeBody = false;
				if (!BodyComp->LeaderPoseComponent.IsValid())
				{
					if (BodyComp->bEnableAnimation)
					{
						FSkeletalAuditGuardOptions BodyRefreshOpts;
						BodyRefreshOpts.bEnableEditorAnimation = true;
						BodyRefreshOpts.bSuppressNotifies = true;
						BodyRefreshOpts.bDisableURO = true;
						BodyRefreshOpts.bUnpauseAnims = true;
						BodyRefreshOpts.bForceAlwaysTickPose = false;
						BodyRefreshOpts.bForceEnableAnimation = false;
						FScopedSkeletalAuditGuard BodyRefreshGuard(BodyComp, BodyRefreshOpts);

						BodyComp->RefreshBoneTransforms();
						if (!WeakBodyComp.IsValid() || !WeakTargetActor.IsValid())
						{
							Report.bSuccess = false;
							Report.SummaryLog = TEXT("[AgentDataOptics — UafEditorPoseFix] FAIL: BodyComponent or TargetActor became invalid during RefreshBoneTransforms.");
							return Report;
						}
						FinalizeBoneTransformsAndRefreshFollowers(BodyComp, /*bMarkRenderDirty=*/true);
						if (!WeakBodyComp.IsValid() || !WeakTargetActor.IsValid())
						{
							Report.bSuccess = false;
							Report.SummaryLog = TEXT("[AgentDataOptics — UafEditorPoseFix] FAIL: BodyComponent or TargetActor became invalid during FinalizeBoneTransform.");
							return Report;
						}
						BodyComp = WeakBodyComp.Get();
						FaceComp = WeakFaceComp.Get();
					}

					const bool bNowFlagValid = PoseIntegrityDetail::FSkinnedMeshProtectedAccessor::ReadOwnHasValidBoneTransform(BodyComp);
					const TArray<FTransform>& NowBodyCS = BodyComp->GetComponentSpaceTransforms();
					const bool bNowCollapsedZero = (bBodyRefHasOffsets && !PoseIntegrityDetail::HasNonZeroBoneTranslation(NowBodyCS));

					if (bNowFlagValid && NowBodyCS.Num() == BodyBoneNum && !bNowCollapsedZero)
					{
						bDidFinalizeBody = true;
					}
					else
					{
						bDidFinalizeBody = PoseIntegrityDetail::WriteComponentSpaceTransformsAndFinalize(BodyComp, BodyRefCS);
					}
				}
				Report.bFinalizedBodyBoneTransforms = bDidFinalizeBody;
			}
		}

		// 3. Align Face structural bones to Body while preserving neutral Face DNA FACIAL_* joints, and finalize Face
		if (IsValid(FaceComp) && FaceComp->GetSkeletalMeshAsset())
		{
			const FReferenceSkeleton& FaceRef = FaceComp->GetSkeletalMeshAsset()->GetRefSkeleton();
			const TArray<FTransform>& FaceRefLocal = FaceRef.GetRefBonePose();
			TArray<FTransform> TargetFaceCS;
			PoseIntegrityDetail::ComputeRefSkeletonComponentSpace(FaceRef, TargetFaceCS);

			const int32 FaceHeadIdx = FaceRef.FindBoneIndex(FName(TEXT("head")));
			TArray<FTransform> BodyLiveCS;
			TBitArray<> BodyEvalMask;
			const bool bHasBodyAlignedCS =
				bAlignFaceStructuralBonesToBody &&
				IsValid(BodyComp) &&
				BodyComp->GetSkeletalMeshAsset() != nullptr &&
				PoseIntegrityDetail::ResolveComponentSpaceTransforms(BodyComp, BodyLiveCS, BodyEvalMask) &&
				BodyLiveCS.Num() == BodyComp->GetSkeletalMeshAsset()->GetRefSkeleton().GetNum();

			if (bHasBodyAlignedCS)
			{
				const FReferenceSkeleton& BodyRef = BodyComp->GetSkeletalMeshAsset()->GetRefSkeleton();
				const FTransform BodyCompToWorld = BodyComp->GetComponentTransform();
				const FTransform FaceCompToWorld = FaceComp->GetComponentTransform();
				const int32 FaceBoneNum = FaceRef.GetNum();

				for (int32 i = 0; i < FaceBoneNum; ++i)
				{
					const FName BName = FaceRef.GetBoneName(i);
					const int32 ParentIdx = FaceRef.GetParentIndex(i);
					const bool bIsFacialOrHeadChild =
						PoseIntegrityDetail::IsFacialBoneName(BName) ||
						(FaceHeadIdx != INDEX_NONE && PoseIntegrityDetail::IsBoneDescendantOf(FaceRef, i, FaceHeadIdx));

					if (!bIsFacialOrHeadChild)
					{
						const int32 BodyIdx = BodyRef.FindBoneIndex(BName);
						const bool bBodyBoneEvaluated = !BodyEvalMask.IsValidIndex(BodyIdx) || BodyEvalMask[BodyIdx];
						if (BodyIdx != INDEX_NONE && BodyLiveCS.IsValidIndex(BodyIdx) && bBodyBoneEvaluated && PoseIntegrityDetail::IsFiniteTransform(BodyLiveCS[BodyIdx]))
						{
							const FTransform BodyBoneWorld = BodyLiveCS[BodyIdx] * BodyCompToWorld;
							TargetFaceCS[i] = BodyBoneWorld.GetRelativeTransform(FaceCompToWorld);
							Report.bAlignedFaceStructuralBones = true;
							continue;
						}
					}

					const FTransform Local = FaceRefLocal.IsValidIndex(i) ? FaceRefLocal[i] : FTransform::Identity;
					if (ParentIdx != INDEX_NONE && ParentIdx < i && TargetFaceCS.IsValidIndex(ParentIdx))
					{
						TargetFaceCS[i] = Local * TargetFaceCS[ParentIdx];
					}
					else
					{
						TargetFaceCS[i] = Local;
					}
				}
			}

			Report.bFinalizedFaceBoneTransforms = PoseIntegrityDetail::WriteComponentSpaceTransformsAndFinalize(FaceComp, TargetFaceCS);
		}

		const FUafMetaHumanEditorPoseReport After = AuditUafMetaHumanEditorPose(TargetActor);
		Report.AfterFaceNeutralMaxDriftMm = After.FaceNeutralMaxDriftMm;
		Report.AfterHeadNeckDesyncMm = After.HeadNeckDesyncMm;
		Report.bSuccess = After.bPassed;

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — UafEditorPoseFix] %s (%s) | FinalizedFace=%s FinalizedBody=%s AlignedStruct=%s BoundUafVars=%s | FaceDrift: %.2fmm->%.2fmm | Desync: %.2fmm->%.2fmm | AfterFailures=[%s]"),
			*TargetActor->GetName(),
			Report.bSuccess ? TEXT("SUCCESS") : TEXT("PARTIAL_OR_FAILED"),
			Report.bFinalizedFaceBoneTransforms ? TEXT("YES") : TEXT("NO"),
			Report.bFinalizedBodyBoneTransforms ? TEXT("YES") : TEXT("NO"),
			Report.bAlignedFaceStructuralBones ? TEXT("YES") : TEXT("NO"),
			Report.bBoundUafVariables ? TEXT("YES") : TEXT("NO"),
			Report.BeforeFaceNeutralMaxDriftMm,
			Report.AfterFaceNeutralMaxDriftMm,
			Report.BeforeHeadNeckDesyncMm,
			Report.AfterHeadNeckDesyncMm,
			*FString::Join(After.FailureCodes, TEXT(", ")));

		return Report;
	}

	FSkeletalBoneStretchReport AuditSkeletalBoneStretchAndProportions(
		USkeletalMeshComponent* TargetComponent,
		float MaxAllowedStretchRatio,
		float MinAllowedCompressionRatio,
		float MinBoneLengthCm,
		const TArray<FName>& OptionalIgnoreBoneSubstrings)
	{
		FSkeletalBoneStretchReport Report;
		if (!TargetComponent || !TargetComponent->GetSkeletalMeshAsset())
		{
			Report.bPassed = false;
			Report.FailureCode = TEXT("SKELETAL_BONE_STRETCH_INVALID_COMPONENT");
			Report.SummaryLog = TEXT("[AgentDataOptics — BoneStretch] FAIL: TargetComponent or SkeletalMesh asset is null.");
			return Report;
		}

		USkeletalMesh* SkelMesh = TargetComponent->GetSkeletalMeshAsset();
		Report.ComponentName = TargetComponent->GetName();
		Report.MeshName = SkelMesh->GetName();

		const FReferenceSkeleton& RefSkel = SkelMesh->GetRefSkeleton();
		if (!PoseIntegrityDetail::FSkinnedMeshProtectedAccessor::ReadHasValidBoneTransform(TargetComponent))
		{
			Report.bPassed = false;
			Report.FailureCode = TEXT("SKELETAL_BONE_STRETCH_INVALID_COMPONENT");
			Report.SummaryLog = FString::Printf(
				TEXT("[AgentDataOptics — BoneStretch] FAIL: %s bone transforms have not been finalized (bHasValidBoneTransform=false)."),
				*Report.ComponentName);
			return Report;
		}

		TArray<FTransform> RefCS;
		PoseIntegrityDetail::ComputeRefSkeletonComponentSpace(RefSkel, RefCS);
		TArray<FTransform> LiveCS;
		TBitArray<> EvaluatedMask;
		PoseIntegrityDetail::ResolveComponentSpaceTransforms(TargetComponent, LiveCS, EvaluatedMask);

		if (LiveCS.Num() != RefSkel.GetNum() || LiveCS.IsEmpty())
		{
			Report.bPassed = false;
			Report.FailureCode = TEXT("SKELETAL_BONE_STRETCH_INVALID_COMPONENT");
			Report.SummaryLog = FString::Printf(
				TEXT("[AgentDataOptics — BoneStretch] FAIL: %s has uninitialized ComponentSpaceTransforms (live=%d, ref=%d)."),
				*Report.ComponentName, LiveCS.Num(), RefSkel.GetNum());
			return Report;
		}

		// Normalize uniform root-bone scale so uniformly scaled characters/animations don't false-fail limb stretch
		double UniformRootScaleRatio = 1.0;
		if (LiveCS.IsValidIndex(0) && RefCS.IsValidIndex(0) && PoseIntegrityDetail::IsFiniteTransform(LiveCS[0]))
		{
			const FVector LiveRootS = LiveCS[0].GetScale3D();
			const FVector RefRootS = RefCS[0].GetScale3D();
			const double LiveScaleTol = FMath::Max(1.0e-4, 1.0e-3 * FMath::Abs(LiveRootS.X));
			const double RefScaleTol = FMath::Max(1.0e-4, 1.0e-3 * FMath::Abs(RefRootS.X));
			const bool bLiveUniform = LiveRootS.X > 1.0e-4 &&
				FMath::IsNearlyEqual(LiveRootS.X, LiveRootS.Y, LiveScaleTol) &&
				FMath::IsNearlyEqual(LiveRootS.X, LiveRootS.Z, LiveScaleTol);
			const bool bRefUniform = RefRootS.X > 1.0e-4 &&
				FMath::IsNearlyEqual(RefRootS.X, RefRootS.Y, RefScaleTol) &&
				FMath::IsNearlyEqual(RefRootS.X, RefRootS.Z, RefScaleTol);
			if (bLiveUniform && bRefUniform)
			{
				UniformRootScaleRatio = LiveRootS.X / RefRootS.X;
			}
		}

		const double MinLenCm = static_cast<double>(FMath::Max(MinBoneLengthCm, 0.01f));
		float WorstLogDeviation = -1.0f;
		bool bWorstBoneIsViolating = false;
		float WorstViolationExcessLogDev = -1.0f;
		float WorstStretchLogDeviation = -1.0f;
		float WorstCompressionLogDeviation = -1.0f;
		const int32 RawBoneNum = FMath::Min(RefSkel.GetRawBoneNum(), RefCS.Num());

		for (int32 i = 0; i < RawBoneNum; ++i)
		{
			const int32 ParentIdx = RefSkel.GetParentIndex(i);
			if (ParentIdx == INDEX_NONE || !RefCS.IsValidIndex(ParentIdx) || !LiveCS.IsValidIndex(ParentIdx))
			{
				continue;
			}
			// Skip bones not evaluated at the active LOD (UE 5.9 leaves unevaluated bones at Identity (0,0,0))
			if ((EvaluatedMask.IsValidIndex(i) && !EvaluatedMask[i]) ||
				(EvaluatedMask.IsValidIndex(ParentIdx) && !EvaluatedMask[ParentIdx]))
			{
				continue;
			}

			const FName BoneName = RefSkel.GetBoneName(i);
			const FString LowerName = BoneName.ToString().ToLower();
			const bool bIsRootMotionPelvisChild = (ParentIdx == 0) &&
				(LowerName.Contains(TEXT("pelvis")) || LowerName.Contains(TEXT("hips")) || LowerName.EndsWith(TEXT("hip")));
			if (LowerName == TEXT("root") || LowerName == TEXT("pelvis") ||
				LowerName == TEXT("hips") || LowerName == TEXT("hip") ||
				bIsRootMotionPelvisChild ||
				LowerName == TEXT("center_of_mass") || LowerName.StartsWith(TEXT("facial_")) ||
				LowerName.Contains(TEXT("ik_")) || LowerName.Contains(TEXT("vb_")) ||
				LowerName.Contains(TEXT("vb ")) || LowerName.Contains(TEXT("target")))
			{
				continue;
			}

			bool bIgnored = false;
			for (const FName& Sub : OptionalIgnoreBoneSubstrings)
			{
				const FString SubStr = Sub.ToString();
				if (!SubStr.IsEmpty() && LowerName.Contains(SubStr.ToLower()))
				{
					bIgnored = true;
					break;
				}
			}
			if (bIgnored) continue;

			const double RestLenCm = FVector::Distance(RefCS[i].GetLocation(), RefCS[ParentIdx].GetLocation());
			if (RestLenCm < MinLenCm) continue;

			const bool bLiveFinite =
				PoseIntegrityDetail::IsFiniteTransform(LiveCS[i]) &&
				PoseIntegrityDetail::IsFiniteTransform(LiveCS[ParentIdx]);
			const double EvalLenCm = bLiveFinite
				? (FVector::Distance(LiveCS[i].GetLocation(), LiveCS[ParentIdx].GetLocation()) / UniformRootScaleRatio)
				: (RestLenCm * 999.0);

			const float Ratio = static_cast<float>(EvalLenCm / RestLenCm);
			++Report.EvaluatedBoneCount;

			Report.MaxBoneStretchRatio = FMath::Max(Report.MaxBoneStretchRatio, Ratio);
			Report.MinBoneCompressionRatio = FMath::Min(Report.MinBoneCompressionRatio, Ratio);

			const float LogDev = FMath::Abs(FMath::Loge(FMath::Max(Ratio, 1.0e-4f)));
			const bool bViolatesStretch = (Ratio > MaxAllowedStretchRatio);
			const bool bViolatesCompress = (Ratio < MinAllowedCompressionRatio);
			if (bViolatesStretch || bViolatesCompress)
			{
				const float ExcessLogDev = bViolatesStretch
					? FMath::Loge(FMath::Max(Ratio, 1.0e-4f) / FMath::Max(MaxAllowedStretchRatio, 1.0e-4f))
					: FMath::Loge(FMath::Max(MinAllowedCompressionRatio, 1.0e-4f) / FMath::Max(Ratio, 1.0e-4f));
				if (!bWorstBoneIsViolating || ExcessLogDev > WorstViolationExcessLogDev)
				{
					bWorstBoneIsViolating = true;
					WorstViolationExcessLogDev = ExcessLogDev;
					Report.WorstBoneName = BoneName.ToString();
					Report.WorstRestLengthCm = static_cast<float>(RestLenCm);
					Report.WorstEvaluatedLengthCm = static_cast<float>(EvalLenCm);
				}
				if (bViolatesStretch)
				{
					WorstStretchLogDeviation = FMath::Max(WorstStretchLogDeviation, ExcessLogDev);
				}
				else
				{
					WorstCompressionLogDeviation = FMath::Max(WorstCompressionLogDeviation, ExcessLogDev);
				}
				Report.StretchedBoneSummaries.Add(FString::Printf(
					TEXT("%s: %.3fx (rest=%.2fcm -> eval=%.2fcm)"),
					*BoneName.ToString(), Ratio, static_cast<float>(RestLenCm), static_cast<float>(EvalLenCm)));
			}
			else if (!bWorstBoneIsViolating && LogDev > WorstLogDeviation)
			{
				WorstLogDeviation = LogDev;
				Report.WorstBoneName = BoneName.ToString();
				Report.WorstRestLengthCm = static_cast<float>(RestLenCm);
				Report.WorstEvaluatedLengthCm = static_cast<float>(EvalLenCm);
			}
		}

		if (Report.EvaluatedBoneCount == 0)
		{
			Report.FailureCode = TEXT("SKELETAL_BONE_STRETCH_INVALID_COMPONENT");
		}
		else if (WorstStretchLogDeviation >= 0.0f && WorstStretchLogDeviation >= WorstCompressionLogDeviation)
		{
			Report.FailureCode = TEXT("SKELETAL_POSE_BONE_STRETCH_DETECTED");
		}
		else if (WorstCompressionLogDeviation >= 0.0f)
		{
			Report.FailureCode = TEXT("SKELETAL_POSE_BONE_COMPRESSION_DETECTED");
		}

		Report.bPassed = Report.FailureCode.IsEmpty();
		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — BoneStretch] %s (%s) | Bones=%d | MaxStretch=%.3fx MinCompress=%.3fx | Worst=%s (%.2fcm->%.2fcm) | Violating=%d"),
			*Report.ComponentName,
			Report.bPassed ? TEXT("PASS") : *Report.FailureCode,
			Report.EvaluatedBoneCount,
			Report.MaxBoneStretchRatio,
			Report.MinBoneCompressionRatio,
			Report.WorstBoneName.IsEmpty() ? TEXT("none") : *Report.WorstBoneName,
			Report.WorstRestLengthCm,
			Report.WorstEvaluatedLengthCm,
			Report.StretchedBoneSummaries.Num());

		return Report;
	}
}

#endif // ADO_WITH_POSE_INTEGRITY

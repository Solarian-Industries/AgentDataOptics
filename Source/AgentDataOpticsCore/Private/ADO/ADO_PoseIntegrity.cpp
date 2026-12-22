// Copyright Solarian Industries LLC. MIT License.
// Pure-C++ Skeletal Pose Integrity, MetaHuman Whole-Rig Head/Body Drift, UAF Editor Pose,
// and Bone Stretch Metrology + Stock-UE-5.9 AutoFix implementation (ZERO UHT macros, ZERO extra plugin deps).

#include "ADO/ADO_PoseIntegrity.h"

#if ADO_WITH_POSE_INTEGRITY

#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"
#include "ADO/ADO_SkinCache.h"

#include "Animation/AnimClassInterface.h"
#include "Animation/AnimInstance.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Engine/AssetUserData.h"
#include "Engine/SkeletalMesh.h"
#include "GameFramework/Actor.h"
#include "Misc/App.h"
#include "Misc/Paths.h"
#include "RHI.h"
#include "ReferenceSkeleton.h"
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
			static bool ReadHasValidBoneTransform(const USkinnedMeshComponent* Comp)
			{
				if (!Comp) return false;
				return static_cast<const FSkinnedMeshProtectedAccessor*>(Comp)->bHasValidBoneTransform != 0;
			}

			static void MarkNeedFlipAndFinalize(USkinnedMeshComponent* Comp)
			{
				if (!Comp) return;
				FSkinnedMeshProtectedAccessor* Acc = static_cast<FSkinnedMeshProtectedAccessor*>(Comp);
				Acc->bNeedToFlipSpaceBaseBuffers = true;
				Comp->FinalizeBoneTransform();
			}
		};

		static void ComputeRefSkeletonComponentSpace(const FReferenceSkeleton& RefSkel, TArray<FTransform>& OutCS)
		{
			const int32 NumBones = RefSkel.GetRawBoneNum();
			OutCS.SetNum(NumBones);
			const TArray<FTransform>& LocalPoses = RefSkel.GetRawRefBonePose();
			for (int32 i = 0; i < NumBones; ++i)
			{
				const int32 ParentIdx = RefSkel.GetRawParentIndex(i);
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
			bool& bOutHasCopyPoseNode,
			bool& bOutCopyPoseUsesAttachedParent,
			bool& bOutHasRigLogicNode)
		{
			if (!AnimClass) return;
			const IAnimClassInterface* AnimIface = IAnimClassInterface::GetFromClass(AnimClass);
			if (!AnimIface) return;

			const UObject* ContainerObj = OptionalInstance ? static_cast<const UObject*>(OptionalInstance) : static_cast<const UObject*>(AnimClass->GetDefaultObject());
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
							if (const FBoolProperty* UseParentProp = CastField<FBoolProperty>(NodeProp->Struct->FindPropertyByName(TEXT("bUseAttachedParent"))))
							{
								if (UseParentProp->GetPropertyValue_InContainer(NodePtr))
								{
									bOutCopyPoseUsesAttachedParent = true;
								}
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
			int32 Cur = RefSkel.GetRawParentIndex(BoneIdx);
			int32 Guard = 0;
			while (Cur != INDEX_NONE && Guard++ < 256)
			{
				if (Cur == AncestorIdx) return true;
				const int32 Next = RefSkel.GetRawParentIndex(Cur);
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

		static void DiscoverMetaHumanComponents(
			AActor* TargetActor,
			USkeletalMeshComponent*& OutBody,
			USkeletalMeshComponent*& OutFace,
			UActorComponent*& OutUafComp)
		{
			OutBody = nullptr;
			OutFace = nullptr;
			OutUafComp = nullptr;
			if (!TargetActor) return;

			TArray<USkeletalMeshComponent*> SkelComps;
			TArray<UActorComponent*> AllComps;
			TargetActor->GetComponents<UActorComponent>(AllComps);
			for (UActorComponent* Comp : AllComps)
			{
				if (!Comp) continue;
				const FString ClassName = Comp->GetClass() ? Comp->GetClass()->GetName() : FString();
				if (!OutUafComp && (ClassName.Contains(TEXT("UAF")) || ClassName.Contains(TEXT("AnimNext"))))
				{
					OutUafComp = Comp;
				}
				if (USkeletalMeshComponent* Skel = Cast<USkeletalMeshComponent>(Comp))
				{
					SkelComps.Add(Skel);
				}
			}

			for (USkeletalMeshComponent* Skel : SkelComps)
			{
				const FString CompName = Skel->GetName();
				const FString MeshName = Skel->GetSkeletalMeshAsset() ? Skel->GetSkeletalMeshAsset()->GetName() : FString();
				const bool bLooksFace =
					CompName.Equals(TEXT("Face"), ESearchCase::IgnoreCase) ||
					CompName.Contains(TEXT("Face"), ESearchCase::IgnoreCase) ||
					MeshName.Contains(TEXT("Face"), ESearchCase::IgnoreCase);
				const bool bLooksBody =
					CompName.Equals(TEXT("Body"), ESearchCase::IgnoreCase) ||
					CompName.Contains(TEXT("Body"), ESearchCase::IgnoreCase) ||
					MeshName.Contains(TEXT("Body"), ESearchCase::IgnoreCase);

				if (bLooksFace && !OutFace)
				{
					OutFace = Skel;
				}
				else if (bLooksBody && !OutBody)
				{
					OutBody = Skel;
				}
			}

			// Fallback by skeleton FACIAL_* bone presence if names are non-standard
			if (!OutFace)
			{
				for (USkeletalMeshComponent* Skel : SkelComps)
				{
					if (Skel == OutBody || !Skel->GetSkeletalMeshAsset()) continue;
					const FReferenceSkeleton& Ref = Skel->GetSkeletalMeshAsset()->GetRefSkeleton();
					for (int32 b = 0; b < Ref.GetRawBoneNum(); ++b)
					{
						if (Ref.GetBoneName(b).ToString().StartsWith(TEXT("FACIAL_"), ESearchCase::IgnoreCase))
						{
							OutFace = Skel;
							break;
						}
					}
					if (OutFace) break;
				}
			}

			if (!OutBody && OutFace)
			{
				if (USkeletalMeshComponent* ParentSkel = Cast<USkeletalMeshComponent>(OutFace->GetAttachParent()))
				{
					OutBody = ParentSkel;
				}
			}
			if (!OutBody)
			{
				for (USkeletalMeshComponent* Skel : SkelComps)
				{
					if (Skel != OutFace)
					{
						OutBody = Skel;
						break;
					}
				}
			}
		}

		struct FUafReflectionScanState
		{
			TSet<const UObject*> VisitedObjects;
			bool bFoundStaleOverridePath = false;
			bool bFoundMissingControlRigRefPoseSync = false;
			bool bFoundUnboundEditorMeshVars = false;
			TArray<FString> Notes;
			int32 VisitedCount = 0;
		};

		static void InspectStringValueForUafIssues(const FString& Value, const FString& ContextLabel, FUafReflectionScanState& State)
		{
			if (Value.Contains(TEXT("/MetaHumanCharacter/Animation/UAF/"), ESearchCase::IgnoreCase))
			{
				State.bFoundStaleOverridePath = true;
				State.Notes.AddUnique(FString::Printf(TEXT("Stale UAF path in %s: %s"), *ContextLabel, *Value));
			}
		}

		static void ScanStructPropertiesForUafIssues(const UStruct* Struct, const void* ContainerPtr, const FString& Prefix, int32 Depth, FUafReflectionScanState& State);

		static void ScanObjectForUafIssues(const UObject* Obj, const FString& Prefix, int32 Depth, FUafReflectionScanState& State)
		{
			if (!Obj || Depth > 4 || State.VisitedCount >= 64) return;
			if (State.VisitedObjects.Contains(Obj)) return;
			State.VisitedObjects.Add(Obj);
			++State.VisitedCount;

			const FString PathName = Obj->GetPathName();
			InspectStringValueForUafIssues(PathName, Prefix, State);
			ScanStructPropertiesForUafIssues(Obj->GetClass(), Obj, Prefix, Depth, State);
		}

		static void ScanSinglePropertyValue(const FProperty* Prop, const void* ValuePtr, const FString& ContextLabel, int32 Depth, FUafReflectionScanState& State)
		{
			if (!Prop || !ValuePtr || Depth > 4) return;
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
				InspectStringValueForUafIssues(StrProp->GetPropertyValue(ValuePtr), ContextLabel, State);
			}
			else if (const FNameProperty* NameProp = CastField<FNameProperty>(Prop))
			{
				InspectStringValueForUafIssues(NameProp->GetPropertyValue(ValuePtr).ToString(), ContextLabel, State);
			}
			else if (const FTextProperty* TextProp = CastField<FTextProperty>(Prop))
			{
				InspectStringValueForUafIssues(TextProp->GetPropertyValue(ValuePtr).ToString(), ContextLabel, State);
			}
			else if (const FSoftObjectProperty* SoftObjProp = CastField<FSoftObjectProperty>(Prop))
			{
				const FSoftObjectPtr SoftPtr = SoftObjProp->GetPropertyValue(ValuePtr);
				InspectStringValueForUafIssues(SoftPtr.ToSoftObjectPath().ToString(), ContextLabel, State);
			}
			else if (const FStructProperty* StructProp = CastField<FStructProperty>(Prop))
			{
				if (StructProp->Struct == TBaseStructure<FSoftObjectPath>::Get())
				{
					const FSoftObjectPath* PathPtr = static_cast<const FSoftObjectPath*>(ValuePtr);
					InspectStringValueForUafIssues(PathPtr->ToString(), ContextLabel, State);
				}
				else if (StructProp->Struct)
				{
					ScanStructPropertiesForUafIssues(StructProp->Struct, ValuePtr, ContextLabel, Depth + 1, State);
				}
			}
			else if (const FObjectPropertyBase* ObjProp = CastField<FObjectPropertyBase>(Prop))
			{
				const UObject* SubObj = ObjProp->GetObjectPropertyValue(ValuePtr);
				const bool bLooksLikeMeshVar =
					PropName.Contains(TEXT("BodyMesh"), ESearchCase::IgnoreCase) ||
					PropName.Contains(TEXT("FaceMesh"), ESearchCase::IgnoreCase) ||
					PropName.Contains(TEXT("TargetMesh"), ESearchCase::IgnoreCase) ||
					PropName.Contains(TEXT("SkeletalMeshComponent"), ESearchCase::IgnoreCase);
				if (bLooksLikeMeshVar && SubObj == nullptr && Depth <= 1)
				{
					State.bFoundUnboundEditorMeshVars = true;
					State.Notes.AddUnique(FString::Printf(TEXT("Unbound null mesh var %s"), *ContextLabel));
				}
				if (SubObj)
				{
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
				const int32 MaxElems = FMath::Min(ArrHelper.Num(), 64);
				for (int32 i = 0; i < MaxElems; ++i)
				{
					ScanSinglePropertyValue(ArrProp->Inner, ArrHelper.GetRawPtr(i),
						FString::Printf(TEXT("%s[%d]"), *ContextLabel, i), Depth + 1, State);
				}
			}
		}

		static void ScanStructPropertiesForUafIssues(const UStruct* Struct, const void* ContainerPtr, const FString& Prefix, int32 Depth, FUafReflectionScanState& State)
		{
			if (!Struct || !ContainerPtr || Depth > 4) return;
			for (TFieldIterator<FProperty> It(Struct); It; ++It)
			{
				const FProperty* Prop = *It;
				if (!Prop) continue;
				const void* ValPtr = Prop->ContainerPtrToValuePtr<void>(ContainerPtr);
				ScanSinglePropertyValue(Prop, ValPtr, FString::Printf(TEXT("%s.%s"), *Prefix, *Prop->GetName()), Depth, State);
			}
		}

		static void WriteComponentSpaceTransformsAndFinalize(USkeletalMeshComponent* Comp, const TArray<FTransform>& NewCS)
		{
			if (!Comp || !Comp->GetSkeletalMeshAsset()) return;
			if (Comp->GetNumComponentSpaceTransforms() != NewCS.Num())
			{
				Comp->AllocateTransformData();
			}
			TArray<FTransform>& EditableCS = Comp->GetEditableComponentSpaceTransforms();
			if (EditableCS.Num() == NewCS.Num())
			{
				EditableCS = NewCS;
#if WITH_EDITOR
				Comp->ApplyEditedComponentSpaceTransforms();
#else
				FSkinnedMeshProtectedAccessor::MarkNeedFlipAndFinalize(Comp);
				Comp->InvalidateCachedBounds();
				Comp->UpdateBounds();
				Comp->MarkRenderTransformDirty();
				Comp->MarkRenderDynamicDataDirty();
#endif
			}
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

		Report.bFaceAttachedToBody = (FaceComponent->GetAttachParent() == BodyComponent);

		// Reflection-inspect main AnimClass & PostProcessInstance for CopyPoseFromMesh and RigLogic
		bool bMainCopyPose = false;
		bool bMainCopyPoseParent = false;
		bool bMainRigLogic = false;
		PoseIntegrityDetail::InspectAnimClassForCopyPoseAndRigLogic(
			FaceComponent->AnimClass, FaceComponent->GetAnimInstance(),
			bMainCopyPose, bMainCopyPoseParent, bMainRigLogic);

		bool bPpCopyPose = false;
		bool bPpCopyPoseParent = false;
		bool bPpRigLogic = false;
		if (UAnimInstance* PostInst = FaceComponent->GetPostProcessInstance())
		{
			PoseIntegrityDetail::InspectAnimClassForCopyPoseAndRigLogic(
				PostInst->GetClass(), PostInst,
				bPpCopyPose, bPpCopyPoseParent, bPpRigLogic);
		}
		else if (UClass* PostBpClass = FaceMesh->GetPostProcessAnimBlueprint().Get())
		{
			PoseIntegrityDetail::InspectAnimClassForCopyPoseAndRigLogic(
				PostBpClass, nullptr,
				bPpCopyPose, bPpCopyPoseParent, bPpRigLogic);
		}

		Report.bFaceRunsCopyPoseFromParent = (bMainCopyPose && bMainCopyPoseParent) || (bPpCopyPose && bPpCopyPoseParent);
		Report.bFaceRunsRigLogic = bMainRigLogic || bPpRigLogic;

		const FReferenceSkeleton& BodyRef = BodyMesh->GetRefSkeleton();
		const FReferenceSkeleton& FaceRef = FaceMesh->GetRefSkeleton();
		TArray<FTransform> BodyRefCS;
		TArray<FTransform> FaceRefCS;
		PoseIntegrityDetail::ComputeRefSkeletonComponentSpace(BodyRef, BodyRefCS);
		PoseIntegrityDetail::ComputeRefSkeletonComponentSpace(FaceRef, FaceRefCS);

		const TArray<FTransform>& BodyLiveCS = BodyComponent->GetComponentSpaceTransforms();
		const TArray<FTransform>& FaceLiveCS = FaceComponent->GetComponentSpaceTransforms();
		const bool bHasBodyLive = (BodyLiveCS.Num() == BodyRefCS.Num() && BodyLiveCS.Num() > 0);
		const bool bHasFaceLive = (FaceLiveCS.Num() == FaceRefCS.Num() && FaceLiveCS.Num() > 0);

		static const TCHAR* StructuralBoneNames[] = {
			TEXT("pelvis"),
			TEXT("spine_01"), TEXT("spine_02"), TEXT("spine_03"), TEXT("spine_04"), TEXT("spine_05"),
			TEXT("clavicle_l"), TEXT("clavicle_r"),
			TEXT("neck_01"), TEXT("neck_02"), TEXT("head")
		};
		static const TCHAR* RbfDriverBoneNames[] = {
			TEXT("neck_01"), TEXT("neck_02"), TEXT("head"), TEXT("clavicle_l"), TEXT("clavicle_r")
		};

		const TArray<FTransform>& FaceRefLocal = FaceRef.GetRawRefBonePose();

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
		if (bHasFaceLive)
		{
			for (const TCHAR* NameStr : RbfDriverBoneNames)
			{
				const FName BName(NameStr);
				const int32 FaceIdx = FaceRef.FindBoneIndex(BName);
				if (FaceIdx == INDEX_NONE || !FaceLiveCS.IsValidIndex(FaceIdx) || !FaceRefLocal.IsValidIndex(FaceIdx)) continue;

				const int32 ParentIdx = FaceRef.GetRawParentIndex(FaceIdx);
				const FTransform LiveLocal = (ParentIdx != INDEX_NONE && FaceLiveCS.IsValidIndex(ParentIdx))
					? FaceLiveCS[FaceIdx].GetRelativeTransform(FaceLiveCS[ParentIdx])
					: FaceLiveCS[FaceIdx];
				const float RotDriftDeg = PoseIntegrityDetail::QuatAngularDistanceDeg(LiveLocal.GetRotation(), FaceRefLocal[FaceIdx].GetRotation());
				Report.MaxRbfDriverNeutralRotDeltaDeg = FMath::Max(Report.MaxRbfDriverNeutralRotDeltaDeg, RotDriftDeg);
			}
		}

		const int32 FaceHeadIdx = FaceRef.FindBoneIndex(FName(TEXT("head")));
		const int32 BodyHeadIdx = BodyRef.FindBoneIndex(FName(TEXT("head")));

		if (bHasFaceLive && FaceHeadIdx != INDEX_NONE && FaceRefCS.IsValidIndex(FaceHeadIdx))
		{
			Report.LiveHeadShiftFromDnaRefMm = static_cast<float>(
				FVector::Distance(FaceLiveCS[FaceHeadIdx].GetLocation(), FaceRefCS[FaceHeadIdx].GetLocation()) * 10.0);
			Report.LiveHeadRotShiftFromDnaRefDeg = PoseIntegrityDetail::QuatAngularDistanceDeg(
				FaceLiveCS[FaceHeadIdx].GetRotation(), FaceRefCS[FaceHeadIdx].GetRotation());

			// Neck shear: change in relative bone vector across head<->neck_01 and neck_01<->spine/pelvis vs DNA RefPose
			const int32 FaceNeckIdx = (FaceRef.FindBoneIndex(FName(TEXT("neck_01"))) != INDEX_NONE)
				? FaceRef.FindBoneIndex(FName(TEXT("neck_01")))
				: FaceRef.FindBoneIndex(FName(TEXT("neck_02")));
			if (FaceNeckIdx != INDEX_NONE && FaceLiveCS.IsValidIndex(FaceNeckIdx) && FaceRefCS.IsValidIndex(FaceNeckIdx))
			{
				const FVector LiveHeadNeck = FaceLiveCS[FaceHeadIdx].GetLocation() - FaceLiveCS[FaceNeckIdx].GetLocation();
				const FVector RefHeadNeck = FaceRefCS[FaceHeadIdx].GetLocation() - FaceRefCS[FaceNeckIdx].GetLocation();
				const float HeadNeckShearMm = static_cast<float>(FVector::Distance(LiveHeadNeck, RefHeadNeck) * 10.0);
				Report.LiveNeckShearMm = FMath::Max(Report.LiveNeckShearMm, HeadNeckShearMm);

				int32 AnchorIdx = FaceRef.FindBoneIndex(FName(TEXT("spine_05")));
				if (AnchorIdx == INDEX_NONE) AnchorIdx = FaceRef.FindBoneIndex(FName(TEXT("spine_04")));
				if (AnchorIdx == INDEX_NONE) AnchorIdx = FaceRef.FindBoneIndex(FName(TEXT("pelvis")));
				if (AnchorIdx == INDEX_NONE) AnchorIdx = FaceRef.GetRawParentIndex(FaceNeckIdx);
				if (AnchorIdx != INDEX_NONE && FaceLiveCS.IsValidIndex(AnchorIdx) && FaceRefCS.IsValidIndex(AnchorIdx))
				{
					const FVector LiveNeckSpine = FaceLiveCS[FaceNeckIdx].GetLocation() - FaceLiveCS[AnchorIdx].GetLocation();
					const FVector RefNeckSpine = FaceRefCS[FaceNeckIdx].GetLocation() - FaceRefCS[AnchorIdx].GetLocation();
					const float NeckSpineShearMm = static_cast<float>(FVector::Distance(LiveNeckSpine, RefNeckSpine) * 10.0);
					Report.LiveNeckShearMm = FMath::Max(Report.LiveNeckShearMm, NeckSpineShearMm);
				}
			}

			if (bHasBodyLive && BodyHeadIdx != INDEX_NONE && BodyLiveCS.IsValidIndex(BodyHeadIdx))
			{
				const FVector FaceHeadWorld = FaceComponent->GetComponentTransform().TransformPosition(FaceLiveCS[FaceHeadIdx].GetLocation());
				const FVector BodyHeadWorld = BodyComponent->GetComponentTransform().TransformPosition(BodyLiveCS[BodyHeadIdx].GetLocation());
				Report.LiveHeadMatchToBodyMm = static_cast<float>(FVector::Distance(FaceHeadWorld, BodyHeadWorld) * 10.0);
			}
		}

		// Evaluate failure codes
		const bool bRefSkeletonMismatch =
			(Report.RefSkeletonHeadDeltaMm > MaxAllowedHeadShiftMm) ||
			(Report.RefSkeletonHeadRotDeltaDeg > MaxAllowedHeadRotDriftDeg) ||
			(Report.MaxSharedRefBoneDeltaMm > MaxAllowedHeadShiftMm);

		const bool bLiveHeadDrifted =
			(Report.LiveHeadShiftFromDnaRefMm > MaxAllowedHeadShiftMm) ||
			(Report.LiveHeadRotShiftFromDnaRefDeg > MaxAllowedHeadRotDriftDeg);

		const bool bFaceCoupledToBody = Report.bFaceAttachedToBody || Report.bFaceRunsCopyPoseFromParent;

		if (bFaceCoupledToBody && bRefSkeletonMismatch)
		{
			Report.FailureCodes.AddUnique(TEXT("METAHUMAN_HEAD_BODY_REFSKELETON_MISMATCH"));
			if (Report.bFaceRunsCopyPoseFromParent || bLiveHeadDrifted)
			{
				Report.FailureCodes.AddUnique(TEXT("METAHUMAN_WHOLE_RIG_HEAD_DRIVEN_BY_UNMATCHED_BODY"));
			}
		}
		else if (Report.bFaceAttachedToBody && Report.bFaceRunsCopyPoseFromParent && bLiveHeadDrifted)
		{
			Report.FailureCodes.AddUnique(TEXT("METAHUMAN_WHOLE_RIG_HEAD_DRIVEN_BY_UNMATCHED_BODY"));
		}

		if (Report.LiveNeckShearMm > MaxAllowedHeadShiftMm)
		{
			Report.FailureCodes.AddUnique(TEXT("METAHUMAN_FACE_NECK_STRETCH_FROM_BODY_COPY"));
		}

		if (Report.MaxRbfDriverNeutralRotDeltaDeg > MaxAllowedHeadRotDriftDeg)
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

		// 1. Detach / re-parent FaceComponent off BodyComponent to BodyComponent->GetAttachParent()
		//    preserving BodyComponent's exact world transform (works for both BP_MetaHuman and offset ACharacter meshes)
		//    and keeping child Grooms attached to FaceComponent cleanly.
		//    Note: This is a static-pose / lookdev workaround — detaching FaceComponent stops ABP_Face_PostProcess's
		//    CopyPoseFromMesh(bUseAttachedParent=true, bCopyCurves=true) from copying both unmatched Body bones
		//    and Body-sourced facial preview curves/Live Link.
		if (FaceComponent->GetAttachParent() == BodyComponent)
		{
			FaceComponent->Modify();
			const FTransform BodyWorldTransform = BodyComponent->GetComponentTransform();
			USceneComponent* BodyParent = BodyComponent->GetAttachParent();
			if (BodyParent)
			{
				FaceComponent->AttachToComponent(BodyParent, FAttachmentTransformRules::KeepWorldTransform);
			}
			else
			{
				FaceComponent->DetachFromComponent(FDetachmentTransformRules::KeepWorldTransform);
			}
			FaceComponent->SetWorldTransform(BodyWorldTransform);
			FaceComponent->UpdateComponentToWorld();
			FaceComponent->MarkRenderTransformDirty();
			Report.bDetachedFaceFromBody = true;
		}

		// 2. Clear main AnimBP if it runs CopyPoseFromMesh
		if (bClearCopyPoseMainAnimBp && FaceComponent->AnimClass != nullptr)
		{
			bool bHasCopyPose = false;
			bool bUsesParent = false;
			bool bHasRigLogic = false;
			PoseIntegrityDetail::InspectAnimClassForCopyPoseAndRigLogic(
				FaceComponent->AnimClass, FaceComponent->GetAnimInstance(),
				bHasCopyPose, bUsesParent, bHasRigLogic);
			if (bHasCopyPose)
			{
				FaceComponent->Modify();
				FaceComponent->SetAnimInstanceClass(nullptr);
				Report.bClearedCopyPoseMainAnimBp = true;
			}
		}

		// 3. Re-initialize Face animation & snap ComponentSpaceTransforms cleanly to Face DNA RefPose
		if (bReinitFaceAnimation)
		{
			if (FaceComponent->bEnableAnimation)
			{
				FaceComponent->InitAnim(/*bForceReinit=*/true);
				FaceComponent->RefreshBoneTransforms();
			}

			// Ensure ComponentSpaceTransforms reflect clean DNA RefPose even when AnimClass is null or bEnableAnimation is false
			if (FaceComponent->AnimClass == nullptr || !FaceComponent->bEnableAnimation)
			{
				TArray<FTransform> FaceRefCS;
				PoseIntegrityDetail::ComputeRefSkeletonComponentSpace(FaceComponent->GetSkeletalMeshAsset()->GetRefSkeleton(), FaceRefCS);
				PoseIntegrityDetail::WriteComponentSpaceTransformsAndFinalize(FaceComponent, FaceRefCS);
			}
			Report.bReinitializedFaceAnim = true;
		}

		const FMetaHumanFaceBodyPoseDriftReport After = AuditMetaHumanFaceBodyPoseDrift(BodyComponent, FaceComponent);
		Report.AfterHeadShiftMm = After.LiveHeadShiftFromDnaRefMm;
		Report.AfterNeckShearMm = After.LiveNeckShearMm;
		Report.bSuccess = After.bPassed;

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — WholeRigHeadPoseFix] %s | Detached=%s ClearedCopyPose=%s ReinitFace=%s | HeadShift: %.2fmm->%.2fmm | NeckShear: %.2fmm->%.2fmm | AfterFailures=[%s]"),
			Report.bSuccess ? TEXT("SUCCESS") : TEXT("PARTIAL_OR_FAILED"),
			Report.bDetachedFaceFromBody ? TEXT("YES") : TEXT("NO"),
			Report.bClearedCopyPoseMainAnimBp ? TEXT("YES") : TEXT("NO"),
			Report.bReinitializedFaceAnim ? TEXT("YES") : TEXT("NO"),
			Report.BeforeHeadShiftMm,
			Report.AfterHeadShiftMm,
			Report.BeforeNeckShearMm,
			Report.AfterNeckShearMm,
			*FString::Join(After.FailureCodes, TEXT(", ")));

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
		PoseIntegrityDetail::DiscoverMetaHumanComponents(TargetActor, BodyComp, FaceComp, UafComp);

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

		// Measure neutral Face pose drift relative to Face DNA RefSkeleton
		if (FaceComp && FaceMesh)
		{
			const FReferenceSkeleton& FaceRef = FaceMesh->GetRefSkeleton();
			TArray<FTransform> FaceRefCS;
			PoseIntegrityDetail::ComputeRefSkeletonComponentSpace(FaceRef, FaceRefCS);
			const TArray<FTransform>& FaceLiveCS = FaceComp->GetComponentSpaceTransforms();

			if (FaceLiveCS.Num() != FaceRefCS.Num() || FaceLiveCS.IsEmpty())
			{
				Report.FaceNeutralMaxDriftMm = 9999.0f;
				Report.FailureCodes.AddUnique(TEXT("UAF_METAHUMAN_FACE_EDITOR_POSE_DEFORMED"));
				Report.DiagnosticNotes.Add(FString::Printf(TEXT("Face ComponentSpaceTransforms count mismatch (live=%d, ref=%d)."), FaceLiveCS.Num(), FaceRefCS.Num()));
			}
			else
			{
				const int32 FaceHeadIdx = FaceRef.FindBoneIndex(FName(TEXT("head")));
				const bool bHasHead = (FaceHeadIdx != INDEX_NONE && FaceLiveCS.IsValidIndex(FaceHeadIdx) && FaceRefCS.IsValidIndex(FaceHeadIdx));
				bool bCheckedAnyDescendant = false;

				for (int32 i = 0; i < FaceRefCS.Num(); ++i)
				{
					if (!PoseIntegrityDetail::IsFiniteTransform(FaceLiveCS[i]))
					{
						Report.FaceNeutralMaxDriftMm = 9999.0f;
						break;
					}
					const FName BName = FaceRef.GetBoneName(i);
					const bool bIsFacialOrHeadChild =
						PoseIntegrityDetail::IsFacialBoneName(BName) ||
						(bHasHead && PoseIntegrityDetail::IsBoneDescendantOf(FaceRef, i, FaceHeadIdx));

					if (bHasHead && bIsFacialOrHeadChild)
					{
						bCheckedAnyDescendant = true;
						const FVector LiveRel = FaceLiveCS[i].GetRelativeTransform(FaceLiveCS[FaceHeadIdx]).GetLocation();
						const FVector RefRel = FaceRefCS[i].GetRelativeTransform(FaceRefCS[FaceHeadIdx]).GetLocation();
						const float DriftMm = static_cast<float>(FVector::Distance(LiveRel, RefRel) * 10.0);
						Report.FaceNeutralMaxDriftMm = FMath::Max(Report.FaceNeutralMaxDriftMm, DriftMm);
					}
					else if (!BodyComp)
					{
						const float DriftMm = static_cast<float>(FVector::Distance(FaceLiveCS[i].GetLocation(), FaceRefCS[i].GetLocation()) * 10.0);
						Report.FaceNeutralMaxDriftMm = FMath::Max(Report.FaceNeutralMaxDriftMm, DriftMm);
					}
				}

				// If Face has a head bone but no FACIAL_* children, also validate head vs neck_01 relative vector
				if (bHasHead && !bCheckedAnyDescendant && BodyComp != nullptr)
				{
					const int32 NeckIdx = FaceRef.FindBoneIndex(FName(TEXT("neck_01")));
					if (NeckIdx != INDEX_NONE && FaceLiveCS.IsValidIndex(NeckIdx))
					{
						const FVector LiveRel = FaceLiveCS[FaceHeadIdx].GetLocation() - FaceLiveCS[NeckIdx].GetLocation();
						const FVector RefRel = FaceRefCS[FaceHeadIdx].GetLocation() - FaceRefCS[NeckIdx].GetLocation();
						Report.FaceNeutralMaxDriftMm = FMath::Max(Report.FaceNeutralMaxDriftMm, static_cast<float>(FVector::Distance(LiveRel, RefRel) * 10.0));
					}
				}

				if (Report.FaceNeutralMaxDriftMm > MaxAllowedFaceDriftMm)
				{
					Report.FailureCodes.AddUnique(TEXT("UAF_METAHUMAN_FACE_EDITOR_POSE_DEFORMED"));
				}
			}
		}

		// Measure Body <-> Face head/neck world desync
		if (BodyComp && BodyMesh && FaceComp && FaceMesh)
		{
			const FReferenceSkeleton& BodyRef = BodyMesh->GetRefSkeleton();
			const FReferenceSkeleton& FaceRef = FaceMesh->GetRefSkeleton();
			const TArray<FTransform>& BodyLiveCS = BodyComp->GetComponentSpaceTransforms();
			const TArray<FTransform>& FaceLiveCS = FaceComp->GetComponentSpaceTransforms();

			static const TCHAR* SyncBones[] = { TEXT("neck_01"), TEXT("neck_02"), TEXT("head") };
			for (const TCHAR* NameStr : SyncBones)
			{
				const FName BName(NameStr);
				const int32 BIdx = BodyRef.FindBoneIndex(BName);
				const int32 FIdx = FaceRef.FindBoneIndex(BName);
				if (BIdx != INDEX_NONE && FIdx != INDEX_NONE &&
					BodyLiveCS.IsValidIndex(BIdx) && FaceLiveCS.IsValidIndex(FIdx) &&
					PoseIntegrityDetail::IsFiniteTransform(BodyLiveCS[BIdx]) &&
					PoseIntegrityDetail::IsFiniteTransform(FaceLiveCS[FIdx]))
				{
					const FVector BodyW = BodyComp->GetComponentTransform().TransformPosition(BodyLiveCS[BIdx].GetLocation());
					const FVector FaceW = FaceComp->GetComponentTransform().TransformPosition(FaceLiveCS[FIdx].GetLocation());
					const float DesyncMm = static_cast<float>(FVector::Distance(BodyW, FaceW) * 10.0);
					Report.HeadNeckDesyncMm = FMath::Max(Report.HeadNeckDesyncMm, DesyncMm);
				}
			}

			if (Report.HeadNeckDesyncMm > MaxAllowedHeadNeckDesyncMm)
			{
				Report.FailureCodes.AddUnique(TEXT("UAF_METAHUMAN_BODY_FACE_NECK_DESYNC"));
			}
		}

		// Zero-link reflection scan of UAF/AnimNext component & AssetUserData graphs
		PoseIntegrityDetail::FUafReflectionScanState ScanState;
		if (UafComp)
		{
			PoseIntegrityDetail::ScanObjectForUafIssues(UafComp, UafComp->GetName(), 0, ScanState);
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
		PoseIntegrityDetail::DiscoverMetaHumanComponents(TargetActor, BodyComp, FaceComp, UafComp);

		// 1. Ensure Body bone transforms are initialized & finalized
		if (BodyComp && BodyComp->GetSkeletalMeshAsset())
		{
			const bool bBodyFlagValid = PoseIntegrityDetail::FSkinnedMeshProtectedAccessor::ReadHasValidBoneTransform(BodyComp);
			const int32 BodyBoneNum = BodyComp->GetSkeletalMeshAsset()->GetRefSkeleton().GetRawBoneNum();
			if (!bBodyFlagValid || BodyComp->GetComponentSpaceTransforms().Num() != BodyBoneNum)
			{
				if (BodyComp->bEnableAnimation)
				{
					BodyComp->RefreshBoneTransforms();
					BodyComp->FinalizeBoneTransform();
				}
				if (!PoseIntegrityDetail::FSkinnedMeshProtectedAccessor::ReadHasValidBoneTransform(BodyComp) ||
					BodyComp->GetComponentSpaceTransforms().Num() != BodyBoneNum)
				{
					TArray<FTransform> BodyRefCS;
					PoseIntegrityDetail::ComputeRefSkeletonComponentSpace(BodyComp->GetSkeletalMeshAsset()->GetRefSkeleton(), BodyRefCS);
					PoseIntegrityDetail::WriteComponentSpaceTransformsAndFinalize(BodyComp, BodyRefCS);
				}
				Report.bFinalizedBodyBoneTransforms = true;
			}
		}

		// 2. Align Face structural bones to Body while preserving neutral Face DNA FACIAL_* joints, and finalize Face
		if (FaceComp && FaceComp->GetSkeletalMeshAsset())
		{
			const FReferenceSkeleton& FaceRef = FaceComp->GetSkeletalMeshAsset()->GetRefSkeleton();
			const TArray<FTransform>& FaceRefLocal = FaceRef.GetRawRefBonePose();
			TArray<FTransform> TargetFaceCS;
			PoseIntegrityDetail::ComputeRefSkeletonComponentSpace(FaceRef, TargetFaceCS);

			const int32 FaceHeadIdx = FaceRef.FindBoneIndex(FName(TEXT("head")));
			const bool bCanAlignToBody =
				bAlignFaceStructuralBonesToBody &&
				BodyComp != nullptr &&
				BodyComp->GetSkeletalMeshAsset() != nullptr &&
				BodyComp->GetComponentSpaceTransforms().Num() == BodyComp->GetSkeletalMeshAsset()->GetRefSkeleton().GetRawBoneNum();

			if (bCanAlignToBody)
			{
				const FReferenceSkeleton& BodyRef = BodyComp->GetSkeletalMeshAsset()->GetRefSkeleton();
				const TArray<FTransform>& BodyLiveCS = BodyComp->GetComponentSpaceTransforms();
				const FTransform BodyCompToWorld = BodyComp->GetComponentTransform();
				const FTransform FaceCompToWorld = FaceComp->GetComponentTransform();

				for (int32 i = 0; i < FaceRef.GetRawBoneNum(); ++i)
				{
					const FName BName = FaceRef.GetBoneName(i);
					const int32 ParentIdx = FaceRef.GetRawParentIndex(i);
					const bool bIsFacialOrHeadChild =
						PoseIntegrityDetail::IsFacialBoneName(BName) ||
						(FaceHeadIdx != INDEX_NONE && PoseIntegrityDetail::IsBoneDescendantOf(FaceRef, i, FaceHeadIdx));

					if (!bIsFacialOrHeadChild)
					{
						const int32 BodyIdx = BodyRef.FindBoneIndex(BName);
						if (BodyIdx != INDEX_NONE && BodyLiveCS.IsValidIndex(BodyIdx) && PoseIntegrityDetail::IsFiniteTransform(BodyLiveCS[BodyIdx]))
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

			PoseIntegrityDetail::WriteComponentSpaceTransformsAndFinalize(FaceComp, TargetFaceCS);
			Report.bFinalizedFaceBoneTransforms = true;
		}

		// 3. Safe reflection variable binding for null Body/Face mesh properties on UAF component (zero UAF link dep)
		if (bTryBindUafMeshVariables && UafComp)
		{
			for (TFieldIterator<FObjectPropertyBase> It(UafComp->GetClass()); It; ++It)
			{
				FObjectPropertyBase* ObjProp = *It;
				if (!ObjProp || !ObjProp->PropertyClass) continue;
				if (ObjProp->GetObjectPropertyValue_InContainer(UafComp) != nullptr) continue;

				const FString PName = ObjProp->GetName();
				UObject* Candidate = nullptr;
				if (PName.Contains(TEXT("Body"), ESearchCase::IgnoreCase) && BodyComp)
				{
					if (BodyComp->IsA(ObjProp->PropertyClass)) Candidate = BodyComp;
					else if (BodyComp->GetSkeletalMeshAsset() && BodyComp->GetSkeletalMeshAsset()->IsA(ObjProp->PropertyClass)) Candidate = BodyComp->GetSkeletalMeshAsset();
				}
				else if ((PName.Contains(TEXT("Face"), ESearchCase::IgnoreCase) || PName.Contains(TEXT("Head"), ESearchCase::IgnoreCase)) && FaceComp)
				{
					if (FaceComp->IsA(ObjProp->PropertyClass)) Candidate = FaceComp;
					else if (FaceComp->GetSkeletalMeshAsset() && FaceComp->GetSkeletalMeshAsset()->IsA(ObjProp->PropertyClass)) Candidate = FaceComp->GetSkeletalMeshAsset();
				}
				if (Candidate)
				{
					UafComp->Modify();
					ObjProp->SetObjectPropertyValue_InContainer(UafComp, Candidate);
					Report.bBoundUafVariables = true;
				}
			}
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
		TArray<FTransform> RefCS;
		PoseIntegrityDetail::ComputeRefSkeletonComponentSpace(RefSkel, RefCS);
		const TArray<FTransform>& LiveCS = TargetComponent->GetComponentSpaceTransforms();

		if (LiveCS.Num() != RefCS.Num() || LiveCS.IsEmpty())
		{
			Report.bPassed = false;
			Report.FailureCode = TEXT("SKELETAL_BONE_STRETCH_INVALID_COMPONENT");
			Report.SummaryLog = FString::Printf(
				TEXT("[AgentDataOptics — BoneStretch] FAIL: %s has uninitialized ComponentSpaceTransforms (live=%d, ref=%d)."),
				*Report.ComponentName, LiveCS.Num(), RefCS.Num());
			return Report;
		}

		const double MinLenCm = static_cast<double>(FMath::Max(MinBoneLengthCm, 0.01f));
		float WorstLogDeviation = -1.0f;

		for (int32 i = 0; i < RefCS.Num(); ++i)
		{
			const int32 ParentIdx = RefSkel.GetRawParentIndex(i);
			if (ParentIdx == INDEX_NONE || !RefCS.IsValidIndex(ParentIdx) || !LiveCS.IsValidIndex(ParentIdx))
			{
				continue;
			}

			const FName BoneName = RefSkel.GetBoneName(i);
			const FString LowerName = BoneName.ToString().ToLower();
			if (LowerName == TEXT("root") || LowerName == TEXT("pelvis") ||
				LowerName.Contains(TEXT("ik_")) || LowerName.Contains(TEXT("vb_")) || LowerName.Contains(TEXT("target")))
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
				? FVector::Distance(LiveCS[i].GetLocation(), LiveCS[ParentIdx].GetLocation())
				: (RestLenCm * 999.0);

			const float Ratio = static_cast<float>(EvalLenCm / RestLenCm);
			++Report.EvaluatedBoneCount;

			Report.MaxBoneStretchRatio = FMath::Max(Report.MaxBoneStretchRatio, Ratio);
			Report.MinBoneCompressionRatio = FMath::Min(Report.MinBoneCompressionRatio, Ratio);

			const float LogDev = FMath::Abs(FMath::Loge(FMath::Max(Ratio, 1.0e-4f)));
			if (LogDev > WorstLogDeviation)
			{
				WorstLogDeviation = LogDev;
				Report.WorstBoneName = BoneName.ToString();
				Report.WorstRestLengthCm = static_cast<float>(RestLenCm);
				Report.WorstEvaluatedLengthCm = static_cast<float>(EvalLenCm);
			}

			if (Ratio > MaxAllowedStretchRatio || Ratio < MinAllowedCompressionRatio)
			{
				Report.StretchedBoneSummaries.Add(FString::Printf(
					TEXT("%s: %.3fx (rest=%.2fcm -> eval=%.2fcm)"),
					*BoneName.ToString(), Ratio, static_cast<float>(RestLenCm), static_cast<float>(EvalLenCm)));
			}
		}

		if (Report.MaxBoneStretchRatio > MaxAllowedStretchRatio)
		{
			Report.FailureCode = TEXT("SKELETAL_POSE_BONE_STRETCH_DETECTED");
		}
		else if (Report.MinBoneCompressionRatio < MinAllowedCompressionRatio)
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

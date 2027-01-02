// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Shared UE 5.9 pure-C++ Data Optics primitives implementation (ZERO UHT macros).

#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_RhiGuards.h"

#include "Animation/AnimInstance.h"
#include "Animation/AnimSequenceBase.h"
#include "Animation/AnimSingleNodeInstance.h"
#include "AnimationRuntime.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "ClothCollisionSource.h"
#include "Components/ActorComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SceneComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkinnedAsset.h"
#include "Engine/StaticMesh.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/WorldSettings.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "Materials/MaterialInterface.h"
#include "Misc/App.h"
#include "Misc/CoreDelegates.h"
#include "RHI.h"
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "Rendering/SkinWeightVertexBuffer.h"
#include "RenderingThread.h"
#include "SceneInterface.h"
#include "StaticMeshResources.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UObject/Package.h"
#include "UObject/UnrealType.h"
#include "UnrealClient.h"

#if WITH_EDITOR
#include "Editor.h"
#include "ShaderCompiler.h"
#endif

namespace ADO_NS
{
	namespace OpticsSharedInternal
	{
		static bool IsArmChainBoneName(const FString& InName)
		{
			const FString Low = InName.ToLower();
			// Toe bones can carry finger names, such as pinkytoe_02_r.
			if (Low.Contains(TEXT("toe")) || Low.Contains(TEXT("clavicle")) || Low.Contains(TEXT("pec")) || Low.Contains(TEXT("breast")) || Low.Contains(TEXT("scapula")))
			{
				return false;
			}
			// Fingers hang off a hand, and callers check parents too. "ring" and "index" alone would also match names like spring_01.
			return Low.Contains(TEXT("upperarm")) ||
				Low.Contains(TEXT("lowerarm")) ||
				Low.Contains(TEXT("forearm")) ||
				Low.Contains(TEXT("hand")) ||
				Low.Contains(TEXT("wrist")) ||
				Low.Contains(TEXT("elbow")) ||
				Low.Contains(TEXT("thumb")) ||
				Low.Contains(TEXT("pinky")) ||
				Low.Contains(TEXT("finger"));
		}

		static bool CallChaosZeroArgBoolGetter(UObject* Obj, const TCHAR* FnName, bool& OutValue)
		{
			if (!IsValid(Obj)) return false;
			UFunction* Fn = Obj->FindFunction(FnName);
			if (!Fn || Fn->ParmsSize == 0) return false;
			FProperty* RetProp = Fn->GetReturnProperty();
			if (!RetProp)
			{
				for (TFieldIterator<FProperty> It(Fn); It; ++It)
				{
					if (It->HasAnyPropertyFlags(CPF_ReturnParm | CPF_OutParm))
					{
						RetProp = *It;
						break;
					}
				}
			}
			FBoolProperty* BoolRet = CastField<FBoolProperty>(RetProp);
			if (!BoolRet) return false;
			TArray<uint8> Parms;
			Parms.AddZeroed(Fn->ParmsSize);
			Obj->ProcessEvent(Fn, Parms.GetData());
			OutValue = BoolRet->GetPropertyValue_InContainer(Parms.GetData());
			return true;
		}

		static bool CallChaosOneBoolSetter(UObject* Obj, const TCHAR* FnName, bool bValue)
		{
			if (!IsValid(Obj)) return false;
			UFunction* Fn = Obj->FindFunction(FnName);
			if (!Fn || Fn->ParmsSize == 0) return false;
			FBoolProperty* BoolParm = nullptr;
			for (TFieldIterator<FProperty> It(Fn); It; ++It)
			{
				if (It->HasAnyPropertyFlags(CPF_Parm) && !It->HasAnyPropertyFlags(CPF_ReturnParm))
				{
					BoolParm = CastField<FBoolProperty>(*It);
					break;
				}
			}
			if (!BoolParm) return false;
			TArray<uint8> Parms;
			Parms.AddZeroed(Fn->ParmsSize);
			BoolParm->SetPropertyValue_InContainer(Parms.GetData(), bValue);
			Obj->ProcessEvent(Fn, Parms.GetData());
			return true;
		}

		static bool IsValidSkelDriverComp(const USkeletalMeshComponent* Cand, const UWorld* ExpectedWorld)
		{
			return IsValid(Cand) &&
				!Cand->IsTemplate() &&
				Cand->IsRegistered() &&
				Cand->GetSkeletalMeshAsset() != nullptr &&
				ExpectedWorld != nullptr &&
				Cand->GetWorld() == ExpectedWorld;
		}

		// Single-hop discovery of a unique external SourceMeshComponent on TargetComp's AnimBP
		// (covering stock UE 5.9 FAnimNode_RetargetPoseFromMesh, FAnimNode_CopyPoseFromMesh, LinkedAnimInstances,
		// CDO fallback, and PostProcessAnimInstance fallback when main/linked instances yield no candidates).
		static USkeletalMeshComponent* FindDirectAnimBpSourceComp(
			const USkeletalMeshComponent* TargetComp,
			const UWorld* ExpectedWorld)
		{
			if (!IsValid(TargetComp))
			{
				return nullptr;
			}
			const bool bIsAnimBpMode = (TargetComp->GetAnimationMode() == EAnimationMode::AnimationBlueprint);
			const UAnimInstance* PostProcInst = TargetComp->GetPostProcessInstance();
			if (!bIsAnimBpMode && !IsValid(PostProcInst))
			{
				return nullptr;
			}

			TArray<const UObject*, TInlineAllocator<8>> PrimaryAnimObjects;
			if (bIsAnimBpMode)
			{
				if (const UAnimInstance* MainInst = TargetComp->GetAnimInstance(); IsValid(MainInst))
				{
					PrimaryAnimObjects.Add(MainInst);
				}
				PRAGMA_DISABLE_DEPRECATION_WARNINGS
				for (const UAnimInstance* LinkedInst : TargetComp->GetLinkedAnimInstances())
				{
					if (IsValid(LinkedInst))
					{
						PrimaryAnimObjects.AddUnique(LinkedInst);
					}
				}
				PRAGMA_ENABLE_DEPRECATION_WARNINGS
				if (PrimaryAnimObjects.Num() == 0 && TargetComp->AnimClass != nullptr)
				{
					if (const UObject* CdoObj = TargetComp->AnimClass->GetDefaultObject(); IsValid(CdoObj))
					{
						PrimaryAnimObjects.Add(CdoObj);
					}
				}
			}

			auto ScanAnimObjectsForUniqueSource = [&](const TArrayView<const UObject* const>& AnimObjs) -> USkeletalMeshComponent*
			{
				TArray<USkeletalMeshComponent*, TInlineAllocator<4>> Candidates;
				auto ConsiderCand = [&](USkeletalMeshComponent* RawCand)
				{
					if (IsValidSkelDriverComp(RawCand, ExpectedWorld) && RawCand != TargetComp)
					{
						Candidates.AddUnique(RawCand);
					}
				};
				auto FindAttachedParentSkelDriver = [&]() -> USkeletalMeshComponent*
				{
					for (USceneComponent* Parent = TargetComp->GetAttachParent(); IsValid(Parent); Parent = Parent->GetAttachParent())
					{
						if (USkeletalMeshComponent* ParentSkel = Cast<USkeletalMeshComponent>(Parent);
							ParentSkel != TargetComp && IsValidSkelDriverComp(ParentSkel, ExpectedWorld))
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
									IsValidSkelDriverComp(SkelObj, ExpectedWorld) && SkelObj != TargetComp)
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

				for (const UObject* AnimObj : AnimObjs)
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
				return (Candidates.Num() == 1) ? Candidates[0] : nullptr;
			};

			if (PrimaryAnimObjects.Num() > 0)
			{
				if (USkeletalMeshComponent* PrimaryMatch = ScanAnimObjectsForUniqueSource(PrimaryAnimObjects))
				{
					return PrimaryMatch;
				}
			}
			// Fallback to PostProcessAnimInstance (e.g. MetaHuman ABP_Face_PostProcess hosting CopyPoseFromMesh)
			// only when primary/linked AnimInstances yielded no unique driver so a secondary PP node cannot create a tie.
			if (IsValid(PostProcInst))
			{
				const UObject* PostProcArr[1] = { PostProcInst };
				return ScanAnimObjectsForUniqueSource(MakeArrayView(PostProcArr, 1));
			}
			return nullptr;
		}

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

		// Evaluates rig front/back chirality strictly from RefSkeleton bind pose transformed by ComponentTransform
		// (preserving negative-scale / mirrored actor handedness while remaining 100% immune to extreme live poses
		// such as All-Fours head-look or Kneeling-in-Prayer plantarflexed toes behind the shins!).
		static bool EvaluateRefPoseForwardPolarity(
			const USkinnedMeshComponent* SkinnedComp,
			bool& OutFlipHandedness)
		{
			OutFlipHandedness = false;
			if (!IsValid(SkinnedComp)) return false;
			const USkinnedAsset* Asset = SkinnedComp->GetSkinnedAsset();
			if (!Asset) return false;
			const FReferenceSkeleton& RefSkel = Asset->GetRefSkeleton();
			const int32 NumBones = RefSkel.GetRawBoneNum();
			if (NumBones <= 0) return false;

			const TArray<FTransform>& RefLocal = RefSkel.GetRawRefBonePose();
			TArray<FTransform> RefCS;
			RefCS.SetNum(NumBones);
			for (int32 b = 0; b < NumBones; ++b)
			{
				const int32 P = RefSkel.GetRawParentIndex(b);
				RefCS[b] = (P != INDEX_NONE && P < b)
					? (RefLocal[b] * RefCS[P])
					: (RefLocal.IsValidIndex(b) ? RefLocal[b] : FTransform::Identity);
			}
			const FTransform CompXf = SkinnedComp->GetComponentTransform();
			auto RefWorldLoc = [&](int32 Idx) -> FVector
			{
				return CompXf.TransformPosition(RefCS[Idx].GetLocation());
			};
			auto FindBoneByNames = [&](std::initializer_list<const TCHAR*> Names) -> int32
			{
				for (const TCHAR* N : Names)
				{
					const int32 Idx = RefSkel.FindBoneIndex(FName(N));
					if (Idx != INDEX_NONE) return Idx;
				}
				return INDEX_NONE;
			};

			const int32 PelvisIdx = FindBoneByNames({ TEXT("pelvis"), TEXT("Hips"), TEXT("mixamorig:Hips"), TEXT("CC_Base_Hip"), TEXT("Bip01_Pelvis"), TEXT("hips") });
			int32 TopIdx = FindBoneByNames({ TEXT("neck_01"), TEXT("Neck"), TEXT("mixamorig:Neck"), TEXT("CC_Base_NeckTwist01"), TEXT("Bip01_Neck"), TEXT("neck"), TEXT("spine_05"), TEXT("spine_04"), TEXT("spine_03"), TEXT("Spine2") });
			int32 LeftLatIdx = FindBoneByNames({ TEXT("clavicle_l"), TEXT("LeftShoulder"), TEXT("mixamorig:LeftShoulder"), TEXT("upperarm_l"), TEXT("LeftArm"), TEXT("mixamorig:LeftArm"), TEXT("shoulder.L"), TEXT("upper_arm.L") });
			int32 RightLatIdx = FindBoneByNames({ TEXT("clavicle_r"), TEXT("RightShoulder"), TEXT("mixamorig:RightShoulder"), TEXT("upperarm_r"), TEXT("RightArm"), TEXT("mixamorig:RightArm"), TEXT("shoulder.R"), TEXT("upper_arm.R") });

			FVector RefUp = CompXf.GetUnitAxis(EAxis::Z).GetSafeNormal();
			if (PelvisIdx != INDEX_NONE && TopIdx != INDEX_NONE)
			{
				const FVector CandUp = (RefWorldLoc(TopIdx) - RefWorldLoc(PelvisIdx)).GetSafeNormal();
				if (!CandUp.IsNearlyZero()) RefUp = CandUp;
			}
			FVector RefLeft = CompXf.GetUnitAxis(EAxis::X).GetSafeNormal();
			if (LeftLatIdx != INDEX_NONE && RightLatIdx != INDEX_NONE)
			{
				const FVector RawL = RefWorldLoc(LeftLatIdx) - RefWorldLoc(RightLatIdx);
				const FVector OrthoL = (RawL - RefUp * FVector::DotProduct(RawL, RefUp)).GetSafeNormal();
				if (!OrthoL.IsNearlyZero()) RefLeft = OrthoL;
			}
			const FVector RefFwdCand = FVector::CrossProduct(RefUp, RefLeft).GetSafeNormal();
			if (RefFwdCand.IsNearlyZero()) return false;

			// 1. Check RefPose EyeMid vs Head/Neck
			FVector PolarityHint = FVector::ZeroVector;
			const int32 EyeL = FindBoneByNames({ TEXT("FACIAL_L_Eye"), TEXT("eye_l"), TEXT("LeftEye"), TEXT("mixamorig:LeftEye"), TEXT("CC_Base_L_Eye"), TEXT("eye.L") });
			const int32 EyeR = FindBoneByNames({ TEXT("FACIAL_R_Eye"), TEXT("eye_r"), TEXT("RightEye"), TEXT("mixamorig:RightEye"), TEXT("CC_Base_R_Eye"), TEXT("eye.R") });
			const int32 HeadIdx = FindBoneByNames({ TEXT("head"), TEXT("Head"), TEXT("mixamorig:Head"), TEXT("CC_Base_Head"), TEXT("Bip01_Head") });
			if (EyeL != INDEX_NONE && EyeR != INDEX_NONE && (HeadIdx != INDEX_NONE || TopIdx != INDEX_NONE))
			{
				const FVector EyeMid = 0.5 * (RefWorldLoc(EyeL) + RefWorldLoc(EyeR));
				const FVector RefPt = RefWorldLoc(HeadIdx != INDEX_NONE ? HeadIdx : TopIdx);
				FVector EyeFwd = EyeMid - RefPt;
				EyeFwd -= RefUp * FVector::DotProduct(EyeFwd, RefUp);
				if (EyeFwd.SizeSquared() > 0.25)
				{
					PolarityHint = EyeFwd.GetSafeNormal();
				}
			}

			// 2. Check RefPose Foot -> Ball/Toe pair
			if (PolarityHint.IsNearlyZero())
			{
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
				auto TryRefFootPair = [&](int32 FIdx, int32 TIdx) -> bool
				{
					if (FIdx == INDEX_NONE || TIdx == INDEX_NONE) return false;
					FVector ToeFwd = RefWorldLoc(TIdx) - RefWorldLoc(FIdx);
					ToeFwd -= RefUp * FVector::DotProduct(ToeFwd, RefUp);
					if (ToeFwd.SizeSquared() > 1.0)
					{
						PolarityHint = ToeFwd.GetSafeNormal();
						return true;
					}
					return false;
				};
				for (const TPair<const TCHAR*, const TCHAR*>& Pair : KnownPairs)
				{
					if (TryRefFootPair(RefSkel.FindBoneIndex(FName(Pair.Key)), RefSkel.FindBoneIndex(FName(Pair.Value))))
					{
						break;
					}
				}
				if (PolarityHint.IsNearlyZero())
				{
					int32 FootL = INDEX_NONE, BallL = INDEX_NONE, FootR = INDEX_NONE, BallR = INDEX_NONE;
					for (int32 b = 0; b < NumBones; ++b)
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
					if (!TryRefFootPair(FootL, BallL))
					{
						TryRefFootPair(FootR, BallR);
					}
				}
			}

			if (PolarityHint.IsNearlyZero())
			{
				return false;
			}
			OutFlipHandedness = (FVector::DotProduct(PolarityHint, RefFwdCand) < -0.20);
			return true;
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

	float GetSafeAnimRateScale(const UAnimSequenceBase* Anim)
	{
		if (!IsValid(Anim) || !FMath::IsFinite(Anim->RateScale))
		{
			return 1.0f;
		}
		const float AbsRate = FMath::Abs(Anim->RateScale);
		// Fallback to 1.0 on zero/sub-epsilon RateScale (never divide by 1e-3); clamp valid non-zero playback rates
		// to [0.05, 20.0] (20x slow-mo to 20x fast-forward malformed-asset sanity bound).
		return (AbsRate > 1.0e-4f) ? FMath::Clamp(AbsRate, 0.05f, 20.0f) : 1.0f;
	}

	FScopedCompanionFaceSync::FScopedCompanionFaceSync(
		USkinnedMeshComponent* BodyComp,
		const USkeletalMeshComponent* AnimDriver,
		const TArray<USkeletalMeshComponent*>* OptionalIntermediates,
		const USkinnedMeshComponent* OptionalExcludeComp)
	{
		Attach(BodyComp, AnimDriver, OptionalIntermediates, OptionalExcludeComp);
	}

	void FScopedCompanionFaceSync::Attach(
		USkinnedMeshComponent* BodyComp,
		const USkeletalMeshComponent* AnimDriver,
		const TArray<USkeletalMeshComponent*>* OptionalIntermediates,
		const USkinnedMeshComponent* OptionalExcludeComp)
	{
		Restore();
		if (!IsValid(BodyComp))
		{
			return;
		}
		USkeletalMeshComponent* FaceSkel = Cast<USkeletalMeshComponent>(FindCompanionFaceSkinnedComponent(BodyComp));
		if (!IsValid(FaceSkel) || !FaceSkel->IsRegistered())
		{
			return;
		}
		if (FaceSkel == BodyComp || FaceSkel == AnimDriver || FaceSkel == OptionalExcludeComp)
		{
			return;
		}
		if (FaceSkel->LeaderPoseComponent.IsValid())
		{
			return;
		}
		if (OptionalIntermediates != nullptr && OptionalIntermediates->Contains(FaceSkel))
		{
			return;
		}
		if (FaceSkel->GetAnimInstance() == nullptr && FaceSkel->GetPostProcessInstance() == nullptr)
		{
			return;
		}
		FSkeletalAuditGuardOptions FaceOpts;
		FaceOpts.bEnableEditorAnimation = true;
		FaceOpts.bEnableEditorCloth = false;
		FaceOpts.bForceEnableAnimation = true;
		FaceOpts.bSuppressNotifies = true;
		FaceOpts.bDisableURO = true;
		FaceOpts.bUnpauseAnims = true;
		FaceOpts.bForceAlwaysTickPose = true;
		FaceGuard.Attach(FaceSkel, FaceOpts);
		WeakFaceSkel = FaceSkel;
		bShouldSync = true;
	}

	void FScopedCompanionFaceSync::Restore()
	{
		FaceGuard.Restore();
		WeakFaceSkel.Reset();
		bShouldSync = false;
	}

	void FScopedCompanionFaceSync::SyncPoseFromBody(bool bMarkRenderDirty)
	{
		if (!bShouldSync)
		{
			return;
		}
		USkeletalMeshComponent* Face = WeakFaceSkel.Get();
		if (!IsValid(Face) || !Face->IsRegistered())
		{
			return;
		}
		// Pass DeltaTime = 0.0f so FAnimNode_CopyPoseFromMesh copies Body's live ComponentSpaceTransforms
		// cleanly without double-advancing facial animation curves or timers.
		Face->TickAnimation(0.0f, false);
		Face = WeakFaceSkel.Get();
		if (!IsValid(Face) || !Face->IsRegistered())
		{
			return;
		}
		Face->RefreshBoneTransforms(nullptr);
		Face = WeakFaceSkel.Get();
		if (!IsValid(Face) || !Face->IsRegistered())
		{
			return;
		}
		FinalizeBoneTransformsAndRefreshFollowers(Face, bMarkRenderDirty);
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

	bool FScopedPlayStepper::CanStep(const UWorld* World)
	{
		return IsValid(World) && World->IsGameWorld() && World->HasBegunPlay() && !World->IsPaused() && !World->bInTick;
	}

	bool FScopedPlayStepper::Begin(UWorld* World, USkinnedMeshComponent* Body, USkinnedMeshComponent* Garment)
	{
		if (bActive || !IsValid(World) || !World->IsGameWorld() || !IsValid(Body) || !IsValid(Garment)) return false;
		if (!CanStep(World))
		{
			Stats.Note = TEXT("Play is paused, has not begun, or is in the middle of a tick, so only the body and garment were stepped.");
			return false;
		}
		WeakWorld = World;
		WeakBody = Body;
		WeakGarment = Garment;
		Stats = FPlayStepStats();
		Stats.bSteppedRealPlay = true;
		bActive = true;

		APlayerController* Player = World->GetFirstPlayerController();
		if (!Player || !Player->IsLocalController())
		{
			Stats.Note = TEXT("No local player, so the view could not be moved to face the body.");
			return true;
		}
		// Look from the front if nothing is in the way there, otherwise from the first clear side.
		const FIntrinsicCharacterFrame Frame = DeriveIntrinsicCharacterFrame(Body, true);
		const FBoxSphereBounds Bounds = Body->Bounds + Garment->Bounds;
		const FVector Forward = Frame.FwdAxis.GetSafeNormal2D(UE_SMALL_NUMBER, FVector::ForwardVector);
		const FVector Side = FVector::CrossProduct(FVector::UpVector, Forward);
		CameraDir = Forward;
		FCollisionQueryParams Query(SCENE_QUERY_STAT(ADOPlayCamera), /*bTraceComplex=*/false, Body->GetOwner());
		Query.AddIgnoredActor(Garment->GetOwner());
		for (const FVector& Dir : { Forward, Side, -Side, -Forward })
		{
			if (!World->LineTraceTestByChannel(Bounds.Origin, Bounds.Origin + Dir * Bounds.SphereRadius * 3.0, ECC_Visibility, Query))
			{
				CameraDir = Dir;
				break;
			}
		}
		FActorSpawnParameters Spawn;
		Spawn.ObjectFlags |= RF_Transient;
		Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		if (ACameraActor* Camera = World->SpawnActor<ACameraActor>(Spawn))
		{
			Camera->GetCameraComponent()->SetFieldOfView(50.0f);
			Camera->GetCameraComponent()->bConstrainAspectRatio = false;
			WeakCamera = Camera;
			WeakPrevViewTarget = Player->GetViewTarget();
			AimCamera();
			Player->SetViewTarget(Camera);
		}
		return true;
	}

	bool WaitForShaders(float MaxSeconds)
	{
#if WITH_EDITOR
		if (!GShaderCompilingManager) return true;
		const double DeadlineSec = FPlatformTime::Seconds() + MaxSeconds;
		while (GShaderCompilingManager->IsCompiling() && FPlatformTime::Seconds() < DeadlineSec)
		{
			GShaderCompilingManager->ProcessAsyncResults(/*bLimitExecutionTime=*/false, /*bBlockOnGlobalShaderCompletion=*/false);
			FPlatformProcess::Sleep(0.02f);
		}
		return !GShaderCompilingManager->IsCompiling();
#else
		return true;
#endif
	}

	bool FScopedPlayStepper::Begin(UWorld* World)
	{
		if (bActive || !CanStep(World)) return false;
		WeakWorld = World;
		Stats = FPlayStepStats();
		Stats.bSteppedRealPlay = true;
		bActive = true;
		return true;
	}

	void FScopedPlayStepper::SetExpectedMotion(USkeletalMeshComponent* AnimDriver, const UAnimSequenceBase* Clip)
	{
		WeakDriver = AnimDriver;
		WeakClip = Clip;
	}

	FScopedPlayStepper::~FScopedPlayStepper()
	{
		UWorld* World = WeakWorld.Get();
		ACameraActor* Camera = WeakCamera.Get();
		if (!IsValid(World) || !IsValid(Camera)) return;
		APlayerController* Player = World->GetFirstPlayerController();
		if (Player && Player->GetViewTarget() == Camera)
		{
			AActor* Prev = WeakPrevViewTarget.Get();
			Player->SetViewTarget(IsValid(Prev) ? Prev : static_cast<AActor*>(Player));
		}
		Camera->Destroy();
	}

	void FScopedPlayStepper::AimCamera()
	{
		ACameraActor* Camera = WeakCamera.Get();
		const USkinnedMeshComponent* Body = WeakBody.Get();
		const USkinnedMeshComponent* Garment = WeakGarment.Get();
		if (!IsValid(Camera) || !IsValid(Body) || !IsValid(Garment)) return;
		const FBoxSphereBounds Bounds = Body->Bounds + Garment->Bounds;
		const FVector Eye = Bounds.Origin + CameraDir * FMath::Max(Bounds.SphereRadius, 60.0) * 2.6;
		Camera->SetActorLocationAndRotation(Eye, (Bounds.Origin - Eye).Rotation());
	}

	void FScopedPlayStepper::ResetCloth()
	{
		USkinnedMeshComponent* Garment = WeakGarment.Get();
		if (USkeletalMeshComponent* Skel = Cast<USkeletalMeshComponent>(Garment); IsValid(Skel))
		{
			Skel->WaitForExistingParallelClothSimulation_GameThread();
			Skel->ForceClothNextUpdateTeleportAndReset();
		}
		else if (IsChaosClothComponent(Garment))
		{
			UFunction* ResetFn = Garment->FindFunction(TEXT("ForceNextUpdateTeleportAndReset"));
			if (ResetFn && ResetFn->NumParms == 0) Garment->ProcessEvent(ResetFn, nullptr);
		}
	}

	bool FScopedPlayStepper::IsGarmentSimulating() const
	{
		USkinnedMeshComponent* Garment = WeakGarment.Get();
		if (!IsValid(Garment) || !Garment->IsRegistered()) return false;
		if (const USkeletalMeshComponent* Skel = Cast<USkeletalMeshComponent>(Garment))
		{
			return !Skel->bDisableClothSimulation && !Skel->IsClothingSimulationSuspended() && Skel->GetClothingSimulationInteractor() != nullptr;
		}
		if (!IsChaosClothComponent(Garment)) return false;
		auto ReadBool = [Garment](const TCHAR* Name, bool bDefault)
		{
			UFunction* Fn = Garment->FindFunction(Name);
			const FBoolProperty* Return = Fn ? CastField<FBoolProperty>(Fn->GetReturnProperty()) : nullptr;
			if (!Return || Fn->NumParms != 1) return bDefault;
			TArray<uint8, TInlineAllocator<16>> Parms;
			Parms.SetNumZeroed(Fn->ParmsSize);
			Garment->ProcessEvent(Fn, Parms.GetData());
			return Return->GetPropertyValue_InContainer(Parms.GetData());
		};
		return ReadBool(TEXT("IsSimulationEnabled"), true) && !ReadBool(TEXT("IsSimulationSuspended"), false);
	}

	bool FScopedPlayStepper::StepFrame(float DeltaSec)
	{
		UWorld* World = WeakWorld.Get();
		if (!bActive || !CanStep(World))
		{
			if (bActive)
			{
				Stats.bStoppedEarly = true;
				Stats.Note = TEXT("Play stopped or paused before the lens had finished.");
			}
			bActive = false;
			return false;
		}
		// The clip time this frame must show. Read before the tick, because game code may change it during the tick.
		const USkeletalMeshComponent* Driver = WeakDriver.Get();
		const UAnimSingleNodeInstance* Before = IsValid(Driver) ? Driver->GetSingleNodeInstance() : nullptr;
		const float ExpectedTime = Before ? Before->GetCurrentTime() : 0.0f;

		AimCamera();
		// Poses tick at most once per GFrameCounter value, and UWorld::Tick does not advance it.
		++GFrameCounter;
		UGameViewportClient* ViewportClient = World->GetGameViewport();
		FViewport* Viewport = ViewportClient ? ViewportClient->Viewport : nullptr;
		const bool bDraw = !GUsingNullRHI && GDynamicRHI != nullptr && FApp::CanEverRender() &&
			Viewport != nullptr && Viewport->GetSizeXY().GetMin() > 0;
		if (!bDraw && World->Scene) World->Scene->IncrementFrameNumber();
		if (bDraw)
		{
			ENQUEUE_RENDER_COMMAND(ADOPlayStepBeginFrame)(
				[FrameCounter = GFrameCounter](FRHICommandListImmediate&)
				{
					GFrameCounterRenderThread = FrameCounter;
					++GFrameNumberRenderThread;
					FCoreDelegates::OnBeginFrameRT.Broadcast();
				});
		}

		// The world scales the step by its time dilation (a slow-motion key, say). Undo that, so motion and cloth stay in step.
		const AWorldSettings* Settings = World->GetWorldSettings();
		const float Dilation = Settings ? FMath::Max(Settings->GetEffectiveTimeDilation(), 1.0e-3f) : 1.0f;
		{
#if WITH_EDITOR
			// Run game code with the Play world as GWorld, as the editor does for a real Play frame.
			const bool bSwitchWorld = World->IsPlayInEditor() && !GIsPlayInEditorWorld;
			UWorld* PrevWorld = bSwitchWorld ? SetPlayInEditorWorld(World) : nullptr;
#endif
			World->Tick(LEVELTICK_All, DeltaSec / Dilation);
#if WITH_EDITOR
			if (bSwitchWorld) RestoreEditorWorld(PrevWorld);
#endif
		}
		World = WeakWorld.Get();
		const bool bWorldAlive = IsValid(World) && World->HasBegunPlay();
		if (bWorldAlive)
		{
			if (USkeletalMeshComponent* Body = Cast<USkeletalMeshComponent>(WeakBody.Get())) Body->WaitForExistingParallelClothSimulation_GameThread();
			if (USkeletalMeshComponent* Garment = Cast<USkeletalMeshComponent>(WeakGarment.Get())) Garment->WaitForExistingParallelClothSimulation_GameThread();
			// Re-read the viewport: game code may have closed it.
			ViewportClient = World->GetGameViewport();
			Viewport = ViewportClient ? ViewportClient->Viewport : nullptr;
			if (bDraw && Viewport)
			{
#if WITH_EDITOR
				const bool bSwitchWorld = World->IsPlayInEditor() && !GIsPlayInEditorWorld;
				UWorld* PrevWorld = bSwitchWorld ? SetPlayInEditorWorld(World) : nullptr;
#endif
				Viewport->Draw(/*bShouldPresent=*/true);
#if WITH_EDITOR
				if (bSwitchWorld) RestoreEditorWorld(PrevWorld);
#endif
			}
		}
		if (bDraw)
		{
			ENQUEUE_RENDER_COMMAND(ADOPlayStepEndFrame)(
				[](FRHICommandListImmediate& RHICmdList)
				{
					FCoreDelegates::OnEndFrameRT.Broadcast();
					RHICmdList.EndFrame();
				});
			FlushRenderingCommands();
		}
		if (!bWorldAlive)
		{
			Stats.bStoppedEarly = true;
			Stats.Note = TEXT("Play stopped before the lens had finished.");
			bActive = false;
			return false;
		}

		++Stats.FrameCount;
		if (const USkinnedMeshComponent* Garment = WeakGarment.Get(); IsValid(Garment) && FApp::CanEverRender() && !GUsingNullRHI)
		{
			if (World->TimeSince(Garment->GetLastRenderTimeOnScreen()) > FMath::Max(0.25f, DeltaSec * 2.0f)) ++Stats.OffCameraFrameCount;
		}
		if (WeakClip.IsValid())
		{
			Driver = WeakDriver.Get();
			UAnimSingleNodeInstance* After = (IsValid(Driver) && Driver->GetAnimationMode() == EAnimationMode::AnimationSingleNode)
				? Driver->GetSingleNodeInstance() : nullptr;
			if (!After || After->GetCurrentAsset() != WeakClip.Get() || !FMath::IsNearlyEqual(After->GetCurrentTime(), ExpectedTime, 1.0e-5f))
			{
				++Stats.MotionMismatchFrameCount;
			}
		}
		return true;
	}

	void AddPlayStepStatsToJson(FJsonObject& Json, const FPlayStepStats& Stats)
	{
		Json.SetBoolField(TEXT("stepped_real_play"), Stats.bSteppedRealPlay);
		Json.SetNumberField(TEXT("play_frame_count"), Stats.FrameCount);
		Json.SetNumberField(TEXT("play_off_camera_frame_count"), Stats.OffCameraFrameCount);
		Json.SetNumberField(TEXT("play_motion_mismatch_frame_count"), Stats.MotionMismatchFrameCount);
		Json.SetBoolField(TEXT("play_stopped_early"), Stats.bStoppedEarly);
		Json.SetStringField(TEXT("play_note"), Stats.Note);
	}

	bool ApplyPlayStepVerdict(const FPlayStepStats& Stats, bool& bInOutPassed, FString& InOutFailureCode, TArray<FString>& InOutFailureCodes)
	{
		if (!Stats.bStoppedEarly && Stats.MotionMismatchFrameCount <= 0) return false;
		// First, because every other finding describes a motion nobody asked for.
		const FString Code(Stats.bStoppedEarly ? TEXT("PLAY_STOPPED_EARLY") : TEXT("PLAY_MOTION_OVERRIDDEN"));
		InOutFailureCodes.Remove(Code);
		InOutFailureCodes.Insert(Code, 0);
		InOutFailureCode = Code;
		bInOutPassed = false;
		return true;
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
		TBitArray<>* OutFilledTranslucentMask,
		float CloserDepthBiasCm)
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
			const bool bSwStrictlyCloser = (CloserDepthBiasCm >= 0.0f) && ((SwD + CloserDepthBiasCm) < GpuD);
			if (bGpuIsBackground || bSwStrictlyCloser)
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

		// Verify forward/back rig chirality strictly from RefPose landmarks transformed by ComponentTransform
		// (preserves mirrored/negative-scale actor handedness while remaining 100% immune to extreme live poses
		// such as All-Fours head-look or Kneeling-in-Prayer plantarflexed insteps resting behind the shins!).
		bool bFlipHandedness = false;
		if (OpticsSharedInternal::EvaluateRefPoseForwardPolarity(SkinnedComp, bFlipHandedness))
		{
			Frame.bPolarityVerified = true;
			if (bFlipHandedness)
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

	bool FindWorstPatchMedian(
		const TArray<FVector>& Points,
		const TArray<float>& Values,
		double CellCm,
		int32 MinPointsPerPatch,
		float& OutMedian,
		TArray<int32>& OutPatchMembers)
	{
		OutMedian = 0.0f;
		OutPatchMembers.Reset();
		if (Points.Num() == 0 || Points.Num() != Values.Num() || CellCm <= 1.0e-3) return false;
		const int32 MinPts = FMath::Max(1, MinPointsPerPatch);
		bool bFound = false;
		TArray<float> Sorted;
		for (int32 Pass = 0; Pass < 2; ++Pass)
		{
			const double Offset = (Pass == 0) ? 0.0 : CellCm * 0.5;
			TMap<FIntVector, TArray<int32>> Cells;
			for (int32 i = 0; i < Points.Num(); ++i)
			{
				if (Points[i].ContainsNaN() || !FMath::IsFinite(Values[i])) continue;
				const FIntVector Key(
					FMath::FloorToInt32((Points[i].X + Offset) / CellCm),
					FMath::FloorToInt32((Points[i].Y + Offset) / CellCm),
					FMath::FloorToInt32((Points[i].Z + Offset) / CellCm));
				Cells.FindOrAdd(Key).Add(i);
			}
			for (const TPair<FIntVector, TArray<int32>>& Cell : Cells)
			{
				if (Cell.Value.Num() < MinPts) continue;
				Sorted.Reset();
				for (int32 Idx : Cell.Value) Sorted.Add(Values[Idx]);
				Sorted.Sort();
				const float Median = Sorted[Sorted.Num() / 2];
				if (!bFound || Median > OutMedian)
				{
					bFound = true;
					OutMedian = Median;
					OutPatchMembers = Cell.Value;
				}
			}
		}
		return bFound;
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

	void FSurfaceTriangleGrid::Build(
		const FActualGpuMeshReadbackData& Mesh,
		const FVector& InOrigin,
		double InCellCm,
		const TBitArray<>* HemNeighborVerts,
		double FloorPoolMaxZ)
	{
		Tris.Reset();
		Cells.Reset();
		Origin = InOrigin;
		CellSizeCm = FMath::Max(InCellCm, 1.0);
		const bool bHasHemMask = (HemNeighborVerts != nullptr && HemNeighborVerts->Num() == Mesh.WorldPositions.Num());
		for (int32 t = 0; t + 2 < Mesh.Indices.Num(); t += 3)
		{
			const int32 I0 = static_cast<int32>(Mesh.Indices[t]);
			const int32 I1 = static_cast<int32>(Mesh.Indices[t + 1]);
			const int32 I2 = static_cast<int32>(Mesh.Indices[t + 2]);
			if (!Mesh.WorldPositions.IsValidIndex(I0) || !Mesh.WorldPositions.IsValidIndex(I1) || !Mesh.WorldPositions.IsValidIndex(I2)) continue;
			if (Mesh.ValidSectionVertexMask.IsValidIndex(I0) && !Mesh.ValidSectionVertexMask[I0]) continue;
			if (Mesh.ValidSectionVertexMask.IsValidIndex(I1) && !Mesh.ValidSectionVertexMask[I1]) continue;
			if (Mesh.ValidSectionVertexMask.IsValidIndex(I2) && !Mesh.ValidSectionVertexMask[I2]) continue;
			const FVector& P0 = Mesh.WorldPositions[I0];
			const FVector& P1 = Mesh.WorldPositions[I1];
			const FVector& P2 = Mesh.WorldPositions[I2];
			if (P0.ContainsNaN() || P1.ContainsNaN() || P2.ContainsNaN()) continue;
			FVector FN = FVector::CrossProduct(P2 - P0, P1 - P0).GetSafeNormal();
			if (FN.IsNearlyZero()) continue;
			if (Mesh.WorldNormals.IsValidIndex(I0) && Mesh.WorldNormals.IsValidIndex(I1) && Mesh.WorldNormals.IsValidIndex(I2))
			{
				const FVector AvgN = (Mesh.WorldNormals[I0] + Mesh.WorldNormals[I1] + Mesh.WorldNormals[I2]).GetSafeNormal();
				if (!AvgN.IsNearlyZero() && FVector::DotProduct(FN, AvgN) < 0.0) FN = -FN;
			}
			const bool bNearHem = bHasHemMask && ((*HemNeighborVerts)[I0] || (*HemNeighborVerts)[I1] || (*HemNeighborVerts)[I2]);
			const bool bOnFloor = (FMath::Max3(P0.Z, P1.Z, P2.Z) <= FloorPoolMaxZ);
			const int32 TIdx = Tris.Add({ P0, P1, P2, FN, bNearHem || bOnFloor });
			const FBox B = (FBox(ForceInit) + P0 + P1 + P2).ExpandBy(0.25);
			const FVector RMin = B.Min - Origin;
			const FVector RMax = B.Max - Origin;
			const FIntVector CMin(FMath::FloorToInt(RMin.X / CellSizeCm), FMath::FloorToInt(RMin.Y / CellSizeCm), FMath::FloorToInt(RMin.Z / CellSizeCm));
			const FIntVector CMax(FMath::FloorToInt(RMax.X / CellSizeCm), FMath::FloorToInt(RMax.Y / CellSizeCm), FMath::FloorToInt(RMax.Z / CellSizeCm));
			if ((CMax.X - CMin.X) > 32 || (CMax.Y - CMin.Y) > 32 || (CMax.Z - CMin.Z) > 32) continue;
			for (int32 cz = CMin.Z; cz <= CMax.Z; ++cz)
				for (int32 cy = CMin.Y; cy <= CMax.Y; ++cy)
					for (int32 cx = CMin.X; cx <= CMax.X; ++cx)
						Cells.FindOrAdd(FIntVector(cx, cy, cz)).Add(TIdx);
		}
	}

	bool FSurfaceTriangleGrid::IsSkinThroughCloth(
		const FVector& SkinPt,
		const FVector& UnitSkinNormal,
		float& OutDepthMm,
		bool bIgnoreHemOrFloorTris,
		const FSkinThroughClothLimits& Limits) const
	{
		OutDepthMm = 0.0f;
		if (Tris.Num() == 0 || UnitSkinNormal.IsNearlyZero()) return false;

		auto RayTri = [](const FVector& Orig, const FVector& Dir, const FTri& Tri, double& OutT) -> bool
		{
			const FVector E1 = Tri.P1 - Tri.P0;
			const FVector E2 = Tri.P2 - Tri.P0;
			const FVector PVec = FVector::CrossProduct(Dir, E2);
			const double Det = FVector::DotProduct(E1, PVec);
			if (FMath::Abs(Det) < 1.0e-8) return false;
			const double InvDet = 1.0 / Det;
			const FVector TVec = Orig - Tri.P0;
			const double U = FVector::DotProduct(TVec, PVec) * InvDet;
			if (U < -1.0e-4 || U > 1.0001) return false;
			const FVector QVec = FVector::CrossProduct(TVec, E1);
			const double V = FVector::DotProduct(Dir, QVec) * InvDet;
			if (V < -1.0e-4 || (U + V) > 1.0001) return false;
			OutT = FVector::DotProduct(E2, QVec) * InvDet;
			return true;
		};

		// Visit every cell the segment [-MaxDepth, +CoverReach] passes near. Stepping by half a cell and looking one cell
		// around each step cannot miss a triangle the segment crosses.
		TSet<int32> Tested;
		double DeepestCm = 0.0;
		const double StepCm = 0.5 * CellSizeCm;
		const int32 NumSteps = FMath::CeilToInt32((Limits.MaxDepthCm + Limits.CoverReachCm) / StepCm);
		for (int32 Step = 0; Step <= NumSteps; ++Step)
		{
			const double AlongCm = FMath::Min(-Limits.MaxDepthCm + static_cast<double>(Step) * StepCm, Limits.CoverReachCm);
			const FVector Rel = SkinPt + UnitSkinNormal * AlongCm - Origin;
			const FIntVector Cell(FMath::FloorToInt(Rel.X / CellSizeCm), FMath::FloorToInt(Rel.Y / CellSizeCm), FMath::FloorToInt(Rel.Z / CellSizeCm));
			for (int32 dz = -1; dz <= 1; ++dz)
			{
				for (int32 dy = -1; dy <= 1; ++dy)
				{
					for (int32 dx = -1; dx <= 1; ++dx)
					{
						const auto* Bucket = Cells.Find(Cell + FIntVector(dx, dy, dz));
						if (!Bucket) continue;
						for (const int32 TIdx : *Bucket)
						{
							bool bSeen = false;
							Tested.Add(TIdx, &bSeen);
							if (bSeen) continue;
							const FTri& Tri = Tris[TIdx];
							if (FVector::DotProduct(Tri.OutN, UnitSkinNormal) < Limits.MinFacingDot) continue;
							double HitT = 0.0;
							if (!RayTri(SkinPt, UnitSkinNormal, Tri, HitT)) continue;
							if (HitT >= -Limits.MinDepthCm && HitT <= Limits.CoverReachCm) return false; // covered
							if (HitT < 0.0 && HitT >= -Limits.MaxDepthCm && !(bIgnoreHemOrFloorTris && Tri.bNearHemOrFloor))
							{
								DeepestCm = FMath::Max(DeepestCm, -HitT);
							}
						}
					}
				}
			}
		}
		OutDepthMm = static_cast<float>(DeepestCm * 10.0);
		return DeepestCm > 0.0;
	}

	int32 CountClothFoldsNotLining(
		const TArray<FClothFoldTri>& Candidates,
		const TArray<FClothFoldTri>& Outward,
		const FVector& Origin,
		FVector* OutMeanLocation)
	{
		if (Candidates.Num() == 0) return 0;
		constexpr double CellCm = 2.0;
		auto CellOf = [&Origin](const FVector& P)
		{
			return FIntVector(
				FMath::FloorToInt((P.X - Origin.X) / CellCm),
				FMath::FloorToInt((P.Y - Origin.Y) / CellCm),
				FMath::FloorToInt((P.Z - Origin.Z) / CellCm));
		};
		// Filed under every cell it spans, so a large triangle is found from anywhere along it. Stretched-out ones that would
		// fill the grid are simply always checked.
		constexpr int64 MaxCellsPerTri = 512;
		TMap<FIntVector, TArray<int32>> Grid;
		TArray<int32> Oversized;
		for (int32 oi = 0; oi < Outward.Num(); ++oi)
		{
			const FClothFoldTri& T = Outward[oi];
			const FVector Lo(FMath::Min3(T.P0.X, T.P1.X, T.P2.X), FMath::Min3(T.P0.Y, T.P1.Y, T.P2.Y), FMath::Min3(T.P0.Z, T.P1.Z, T.P2.Z));
			const FVector Hi(FMath::Max3(T.P0.X, T.P1.X, T.P2.X), FMath::Max3(T.P0.Y, T.P1.Y, T.P2.Y), FMath::Max3(T.P0.Z, T.P1.Z, T.P2.Z));
			const FIntVector A = CellOf(Lo), B = CellOf(Hi);
			if (static_cast<int64>(B.X - A.X + 1) * (B.Y - A.Y + 1) * (B.Z - A.Z + 1) > MaxCellsPerTri)
			{
				Oversized.Add(oi);
				continue;
			}
			for (int32 z = A.Z; z <= B.Z; ++z)
				for (int32 y = A.Y; y <= B.Y; ++y)
					for (int32 x = A.X; x <= B.X; ++x)
						Grid.FindOrAdd(FIntVector(x, y, z)).Add(oi);
		}
		// Distance is measured to the outer triangle, not its centre, so coarser or differently cut linings are still
		// recognised without a wide search that would swallow a real 10 to 25 mm fold.
		auto IsBackedBy = [&Outward](const FClothFoldTri& Cand, int32 oi) -> bool
		{
			const FClothFoldTri& Out = Outward[oi];
			if (FVector::DotProduct(Cand.Norm, Out.Norm) > -0.45) return false;
			const FVector Delta = FMath::ClosestPointOnTriangleToPoint(Cand.Cent, Out.P0, Out.P1, Out.P2) - Cand.Cent;
			const double Along = FVector::DotProduct(Delta, Out.Norm);
			return Along >= -0.05 && Along <= 0.85 && Delta.SizeSquared() - Along * Along <= 0.50 * 0.50;
		};
		auto IsLining = [&](const FClothFoldTri& Cand) -> bool
		{
			for (const int32 oi : Oversized)
			{
				if (IsBackedBy(Cand, oi)) return true;
			}
			const FIntVector CK = CellOf(Cand.Cent);
			for (int32 dz = -1; dz <= 1; ++dz)
				for (int32 dy = -1; dy <= 1; ++dy)
					for (int32 dx = -1; dx <= 1; ++dx)
					{
						const TArray<int32>* Bucket = Grid.Find(CK + FIntVector(dx, dy, dz));
						if (!Bucket) continue;
						for (const int32 oi : *Bucket)
						{
							if (IsBackedBy(Cand, oi)) return true;
						}
					}
			return false;
		};
		int32 Count = 0;
		FVector Sum = FVector::ZeroVector;
		for (const FClothFoldTri& Cand : Candidates)
		{
			if (IsLining(Cand)) continue;
			++Count;
			Sum += Cand.Cent;
		}
		if (OutMeanLocation && Count > 0) *OutMeanLocation = Sum / static_cast<double>(Count);
		return Count;
	}

	FClothPouchReading MeasureClothPouch(
		const FActualGpuMeshReadbackData& Cloth,
		const FActualGpuMeshReadbackData& Body,
		const FClothPouchBand& Band)
	{
		FClothPouchReading Out;
		const double BandCm = Band.TopUpCm - Band.BottomUpCm;
		if (BandCm < 8.0) return Out;

		constexpr int32 NumSlices = 12;
		constexpr double MidlineHalfCm = 3.5;
		const double StepCm = BandCm / static_cast<double>(NumSlices);
		struct FProfile
		{
			float Fwd[NumSlices] = {};
			bool bOk[NumSlices] = {};
			bool bMidline[NumSlices] = {};
		};
		// How far forward the surface reaches in each height slice (85th percentile, so a stray point doesn't set it).
		auto BuildProfile = [&](const FActualGpuMeshReadbackData& Mesh, FProfile& P)
		{
			TArray<float> SliceFwds[NumSlices];
			for (int32 v = 0; v < Mesh.WorldPositions.Num(); ++v)
			{
				if (Mesh.ValidSectionVertexMask.IsValidIndex(v) && !Mesh.ValidSectionVertexMask[v]) continue;
				if (Mesh.WorldPositions[v].ContainsNaN()) continue;
				if (Mesh.WorldNormals.IsValidIndex(v) && FVector::DotProduct(Mesh.WorldNormals[v], Band.Fwd) < 0.05) continue;
				const FVector Rel = Mesh.WorldPositions[v] - Band.Origin;
				const double UpCm = FVector::DotProduct(Rel, Band.Up);
				const double AbsLeft = FMath::Abs(FVector::DotProduct(Rel, Band.Left));
				const double FwdCm = FVector::DotProduct(Rel, Band.Fwd);
				if (UpCm < Band.BottomUpCm || UpCm > Band.TopUpCm || AbsLeft > Band.MaxAbsLeftCm || FwdCm <= 0.5) continue;
				const int32 S = FMath::Clamp(FMath::FloorToInt((Band.TopUpCm - UpCm) / StepCm), 0, NumSlices - 1);
				SliceFwds[S].Add(static_cast<float>(FwdCm));
				if (AbsLeft <= MidlineHalfCm) P.bMidline[S] = true;
			}
			for (int32 S = 0; S < NumSlices; ++S)
			{
				TArray<float>& F = SliceFwds[S];
				if (F.Num() < 3) continue;
				F.Sort();
				const float Idx = 0.85f * static_cast<float>(F.Num() - 1);
				const int32 Lo = FMath::FloorToInt(Idx);
				P.Fwd[S] = FMath::Lerp(F[Lo], F[FMath::Min(Lo + 1, F.Num() - 1)], Idx - static_cast<float>(Lo));
				P.bOk[S] = true;
			}
		};
		FProfile ClothP, BodyP;
		BuildProfile(Cloth, ClothP);

		int32 NumOk = 0, NumMidline = 0, First = INDEX_NONE, Last = INDEX_NONE;
		for (int32 S = 0; S < NumSlices; ++S)
		{
			if (!ClothP.bOk[S]) continue;
			++NumOk;
			if (ClothP.bMidline[S]) ++NumMidline;
			if (First == INDEX_NONE) First = S;
			Last = S;
		}
		if (NumOk == 0) return Out;
		if (NumMidline * 2 < NumOk)
		{
			Out.bOpenFront = true;
			return Out;
		}
		Out.bMeasured = true;
		BuildProfile(Body, BodyP);

		for (int32 S = First + 1; S < Last; ++S)
		{
			if (!ClothP.bOk[S]) continue;
			// A pouch stands out past the cloth both above and below it. Cloth that only slopes one way scores 0.
			int32 Above = INDEX_NONE, Below = INDEX_NONE;
			for (int32 k = First; k < S; ++k)
				if (ClothP.bOk[k] && (Above == INDEX_NONE || ClothP.Fwd[k] < ClothP.Fwd[Above])) Above = k;
			for (int32 k = S + 1; k <= Last; ++k)
				if (ClothP.bOk[k] && (Below == INDEX_NONE || ClothP.Fwd[k] < ClothP.Fwd[Below])) Below = k;
			if (Above == INDEX_NONE || Below == INDEX_NONE) continue;
			if (ClothP.Fwd[S] <= ClothP.Fwd[Above] + 0.15f || ClothP.Fwd[S] <= ClothP.Fwd[Below] + 0.15f) continue;

			const float Alpha = static_cast<float>(S - Above) / static_cast<float>(Below - Above);
			float BulgeMm = FMath::Max(0.0f, (ClothP.Fwd[S] - FMath::Lerp(ClothP.Fwd[Above], ClothP.Fwd[Below], Alpha)) * 10.0f);
			if (BodyP.bOk[S] && BodyP.bOk[Above] && BodyP.bOk[Below])
			{
				const float BodyMm = (BodyP.Fwd[S] - FMath::Lerp(BodyP.Fwd[Above], BodyP.Fwd[Below], Alpha)) * 10.0f;
				BulgeMm = FMath::Max(0.0f, BulgeMm - FMath::Max(0.0f, BodyMm));
			}
			if (BulgeMm > Out.BulgeMm)
			{
				Out.BulgeMm = BulgeMm;
				const double UpCm = Band.TopUpCm - (static_cast<double>(S) + 0.5) * StepCm;
				Out.Location = Band.Origin + Band.Up * UpCm + Band.Fwd * static_cast<double>(ClothP.Fwd[S]);
			}
			if (BulgeMm < 6.0f) continue;
			for (int32 k = S + 1; k <= FMath::Min(S + 2, Last); ++k)
			{
				const double InwardCm = static_cast<double>(ClothP.Fwd[S] - ClothP.Fwd[k]);
				if (!ClothP.bOk[k] || InwardCm <= 0.35) continue;
				const double DownCm = static_cast<double>(k - S) * StepCm;
				Out.LipDeg = FMath::Max(Out.LipDeg, static_cast<float>(FMath::RadiansToDegrees(FMath::Atan2(InwardCm, DownCm))));
			}
		}

		TArray<FClothFoldTri> Outward, Folded;
		auto IsUsable = [&Cloth](int32 I)
		{
			return Cloth.WorldPositions.IsValidIndex(I) && !Cloth.WorldPositions[I].ContainsNaN() &&
				(!Cloth.ValidSectionVertexMask.IsValidIndex(I) || Cloth.ValidSectionVertexMask[I]);
		};
		for (int32 t = 0; t + 2 < Cloth.Indices.Num(); t += 3)
		{
			const int32 I0 = static_cast<int32>(Cloth.Indices[t]);
			const int32 I1 = static_cast<int32>(Cloth.Indices[t + 1]);
			const int32 I2 = static_cast<int32>(Cloth.Indices[t + 2]);
			if (!IsUsable(I0) || !IsUsable(I1) || !IsUsable(I2)) continue;
			const FVector& P0 = Cloth.WorldPositions[I0];
			const FVector& P1 = Cloth.WorldPositions[I1];
			const FVector& P2 = Cloth.WorldPositions[I2];
			const FVector Cent = (P0 + P1 + P2) / 3.0;
			const FVector Rel = Cent - Band.Origin;
			const double UpCm = FVector::DotProduct(Rel, Band.Up);
			if (UpCm < Band.BottomUpCm - 2.0 || UpCm > Band.TopUpCm + 2.0) continue;
			if (FVector::DotProduct(Rel, Band.Fwd) <= 0.5 || FMath::Abs(FVector::DotProduct(Rel, Band.Left)) > Band.MaxAbsLeftCm) continue;
			const FVector N = FVector::CrossProduct(P2 - P0, P1 - P0).GetSafeNormal();
			if (N.IsNearlyZero()) continue;
			const double NFwd = FVector::DotProduct(N, Band.Fwd);
			const double NUp = FVector::DotProduct(N, Band.Up);
			if (NFwd > 0.15)
			{
				Outward.Add({ P0, P1, P2, Cent, N });
			}
			else if (UpCm >= Band.BottomUpCm && UpCm <= Band.TopUpCm && NFwd < -0.25 && (NUp < -0.35 || NUp > 0.25))
			{
				Folded.Add({ P0, P1, P2, Cent, N });
			}
		}
		FVector FoldLocation = Out.Location;
		Out.FoldTriCount = CountClothFoldsNotLining(Folded, Outward, Band.Origin, &FoldLocation);
		if (Out.BulgeMm <= 0.0f) Out.Location = FoldLocation;
		return Out;
	}

	void BuildArmVertexMask(
		const USkinnedMeshComponent* SkinnedComp,
		int32 LodIdx,
		int32 NumVerts,
		TBitArray<>& OutIsArmVert)
	{
		OutIsArmVert.Init(false, FMath::Max(NumVerts, 0));
		if (!SkinnedComp || NumVerts <= 0) return;
		const USkinnedAsset* SkAsset = SkinnedComp->GetSkinnedAsset();
		const FSkeletalMeshRenderData* RD = SkinnedComp->GetSkeletalMeshRenderData();
		if (!SkAsset || !RD || !RD->LODRenderData.IsValidIndex(LodIdx)) return;

		const FReferenceSkeleton& RefSkel = SkAsset->GetRefSkeleton();
		const int32 NumBones = RefSkel.GetNum();
		TBitArray<> BoneIsArm(false, NumBones);
		for (int32 b = 0; b < NumBones; ++b)
		{
			int32 Cur = b;
			int32 Hop = 0;
			while (Cur >= 0 && Cur < NumBones && Hop++ < NumBones)
			{
				if (OpticsSharedInternal::IsArmChainBoneName(RefSkel.GetBoneName(Cur).ToString()))
				{
					BoneIsArm[b] = true;
					break;
				}
				Cur = RefSkel.GetParentIndex(Cur);
			}
		}

		const FSkeletalMeshLODRenderData& LodRD = RD->LODRenderData[LodIdx];
		const FSkinWeightVertexBuffer* SW = SkinnedComp->GetSkinWeightBuffer(LodIdx);
		if (!SW || !IsSkinWeightsCPUAccessible(SW, static_cast<uint32>(NumVerts))) return;
		const int32 MaxInf = static_cast<int32>(SW->GetMaxBoneInfluences());

		for (const FSkelMeshRenderSection& Sec : LodRD.RenderSections)
		{
			if (Sec.bDisabled) continue;
			const uint32 EndV = FMath::Min<uint32>(Sec.BaseVertexIndex + Sec.NumVertices, static_cast<uint32>(NumVerts));
			for (uint32 v = Sec.BaseVertexIndex; v < EndV; ++v)
			{
				float ArmW = 0.0f;
				for (int32 inf = 0; inf < MaxInf; ++inf)
				{
					const uint16 RawW = SW->GetBoneWeight(v, inf);
					if (RawW == 0) continue;
					const uint32 LocBone = SW->GetBoneIndex(v, inf);
					if (Sec.BoneMap.IsValidIndex(static_cast<int32>(LocBone)))
					{
						const int32 RefBone = static_cast<int32>(Sec.BoneMap[LocBone]);
						if (RefBone >= 0 && RefBone < NumBones && BoneIsArm[RefBone])
						{
							ArmW += static_cast<float>(RawW) / 65535.0f;
						}
					}
				}
				if (ArmW >= 0.45f)
				{
					OutIsArmVert[static_cast<int32>(v)] = true;
				}
			}
		}
	}

	bool MakeFrontWaistBand(
		const FVector& Pelvis,
		const FVector& Neck,
		const FVector& LeftHint,
		const FVector& FwdHint,
		FClothPouchBand& Out)
	{
		const double SpanCm = FVector::Distance(Pelvis, Neck);
		if (!(SpanCm > 10.0)) return false;
		const FVector Up = (Neck - Pelvis) / SpanCm;
		const FVector Left = (LeftHint - Up * FVector::DotProduct(LeftHint, Up)).GetSafeNormal();
		FVector Fwd = FVector::CrossProduct(Up, Left).GetSafeNormal();
		if (Left.IsNearlyZero() || Fwd.IsNearlyZero()) return false;
		if (FVector::DotProduct(Fwd, FwdHint) < 0.0) Fwd = -Fwd;
		Out.Origin = Pelvis;
		Out.Up = Up;
		Out.Left = Left;
		Out.Fwd = Fwd;
		// From just above the hips to just below the bust.
		Out.BottomUpCm = SpanCm * 0.03;
		Out.TopUpCm = SpanCm * 0.40;
		// Narrow enough to leave out the creases an arm presses into the sides.
		Out.MaxAbsLeftCm = SpanCm * 0.19;
		return true;
	}

	FClothPouchReading MeasureFrontWaistPouch(
		const FActualGpuMeshReadbackData& Cloth,
		const USkinnedMeshComponent* ClothComp,
		const FActualGpuMeshReadbackData& Body,
		const USkinnedMeshComponent* BodyComp,
		const FClothPouchBand& FallbackBand)
	{
		FClothPouchBand Band = FallbackBand;
		if (IsValid(BodyComp))
		{
			FHumanoidSkeletonLandmarks LM;
			ResolveHumanoidSkeletonLandmarks(BodyComp, LM, /*bAllowRefPoseFallback=*/true);
			if (LM.bHasPelvis && (LM.bHasNeck || LM.bHasSpineTop))
			{
				const FIntrinsicCharacterFrame Frame = DeriveIntrinsicCharacterFrame(BodyComp, /*bAllowRefPoseFallback=*/true);
				MakeFrontWaistBand(LM.PelvisLoc, LM.bHasNeck ? LM.NeckLoc : LM.SpineTopLoc, Frame.LeftAxis, Frame.FwdAxis, Band);
				// The lap would hide a pouch, so say nothing was measured instead of reading 0.
				if (LM.bHasThighs &&
					(FVector::DotProduct(LM.KneeLLoc - LM.ThighLLoc, Band.Up) > 0.0 ||
					 FVector::DotProduct(LM.KneeRLoc - LM.ThighRLoc, Band.Up) > 0.0))
				{
					return FClothPouchReading();
				}
			}
		}
		// A hand or sleeve in front of the body is not the waist.
		auto WithoutArms = [](const FActualGpuMeshReadbackData& In, const USkinnedMeshComponent* Comp, FActualGpuMeshReadbackData& Copy)
			-> const FActualGpuMeshReadbackData&
		{
			return CopyWithoutArms(In, Comp, Copy) ? Copy : In;
		};
		FActualGpuMeshReadbackData ClothCopy, BodyCopy;
		return MeasureClothPouch(WithoutArms(Cloth, ClothComp, ClothCopy), WithoutArms(Body, BodyComp, BodyCopy), Band);
	}

	bool CopyWithoutArms(
		const FActualGpuMeshReadbackData& In,
		const USkinnedMeshComponent* Comp,
		FActualGpuMeshReadbackData& Out)
	{
		if (!IsValid(Comp) || !In.bVerticesInRenderOrder) return false;
		TBitArray<> IsArm;
		BuildArmVertexMask(Comp, In.ActiveLOD, In.WorldPositions.Num(), IsArm);
		if (IsArm.Find(true) == INDEX_NONE) return false;
		Out = In;
		if (Out.ValidSectionVertexMask.Num() != In.WorldPositions.Num())
		{
			Out.ValidSectionVertexMask.Init(true, In.WorldPositions.Num());
		}
		for (int32 v = 0; v < IsArm.Num(); ++v)
		{
			if (IsArm[v]) Out.ValidSectionVertexMask[v] = false;
		}
		return true;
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

	bool IsExcludedMetaHumanInternalSlotName(const FString& SlotOrMaterialName, bool bIsCompanionFaceMesh)
	{
		if (SlotOrMaterialName.IsEmpty())
		{
			return false;
		}
		const FString Low = SlotOrMaterialName.ToLower();
		// Always exclude MetaHuman explicit invisible M_Hide / MID_M_Hide_* geometry (opacity-masked 0 internal patches)
		// without matching legitimate materials like "cowhide" or "leather_hide".
		if (Low.Contains(TEXT("m_hide")) || Low.Contains(TEXT("mi_hide")) || Low.Contains(TEXT("mid_hide")) ||
			(bIsCompanionFaceMesh && HasAlphaToken(Low, TEXT("hide"))))
		{
			return true;
		}
		if (!bIsCompanionFaceMesh)
		{
			return false;
		}
		return Low.Contains(TEXT("eyeocclusion")) || Low.Contains(TEXT("eyeshell")) ||
			Low.Contains(TEXT("eyeedge")) || Low.Contains(TEXT("eyerefractive")) ||
			Low.Contains(TEXT("tearline")) || Low.Contains(TEXT("cartilage")) ||
			Low.Contains(TEXT("saliva")) || Low.Contains(TEXT("eyelash")) ||
			Low.Contains(TEXT("eyebrow")) || Low.Contains(TEXT("teeth")) ||
			Low.Contains(TEXT("fuzz"));
	}

	bool BuildExcludedHiddenMaterialVertexMask(
		const UPrimitiveComponent* Comp,
		int32 ActiveLod,
		TBitArray<>& OutExcludedMask,
		bool bIsCompanionFaceMesh)
	{
		OutExcludedMask.Empty();
		if (!IsValid(Comp))
		{
			return false;
		}
		if (const USkinnedMeshComponent* Skinned = Cast<USkinnedMeshComponent>(Comp))
		{
			const USkeletalMesh* SkelMesh = Cast<USkeletalMesh>(Skinned->GetSkinnedAsset());
			if (!IsValid(SkelMesh))
			{
				return false;
			}
			const FSkeletalMeshRenderData* RD = SkelMesh->GetResourceForRendering();
			if (!RD || RD->LODRenderData.Num() == 0)
			{
				return false;
			}
			const int32 LodIdx = FMath::Clamp(ActiveLod, 0, RD->LODRenderData.Num() - 1);
			const FSkeletalMeshLODRenderData& LodRD = RD->LODRenderData[LodIdx];
			const int32 NumVerts = static_cast<int32>(LodRD.GetNumVertices());
			if (NumVerts <= 0)
			{
				return false;
			}

			const FSkeletalMeshLODInfo* LodInfo = SkelMesh->GetLODInfo(LodIdx);
			const TArray<FSkeletalMaterial>& MeshMats = SkelMesh->GetMaterials();
			bool bAnyExcluded = false;
			OutExcludedMask.Init(false, NumVerts);

			for (int32 SectionIdx = 0; SectionIdx < LodRD.RenderSections.Num(); ++SectionIdx)
			{
				const FSkelMeshRenderSection& Sec = LodRD.RenderSections[SectionIdx];
				int32 MatSlotIdx = static_cast<int32>(Sec.MaterialIndex);
				// UE 5.9 SkeletalMeshSceneProxy.cpp:218-228: LODMaterialMap is indexed by SectionIdx (NOT Sec.MaterialIndex).
				if (LodInfo && LodInfo->LODMaterialMap.IsValidIndex(SectionIdx) &&
					MeshMats.IsValidIndex(LodInfo->LODMaterialMap[SectionIdx]))
				{
					MatSlotIdx = LodInfo->LODMaterialMap[SectionIdx];
				}
				FString CombinedName;
				if (MeshMats.IsValidIndex(MatSlotIdx))
				{
					CombinedName += MeshMats[MatSlotIdx].MaterialSlotName.ToString();
					CombinedName += TEXT(" ");
				}
				const UMaterialInterface* ActiveMat = Skinned->GetMaterial(MatSlotIdx);
				if (!ActiveMat && MeshMats.IsValidIndex(MatSlotIdx))
				{
					ActiveMat = MeshMats[MatSlotIdx].MaterialInterface;
				}
				if (ActiveMat)
				{
					CombinedName += ActiveMat->GetName();
				}
				if (IsExcludedMetaHumanInternalSlotName(CombinedName, bIsCompanionFaceMesh))
				{
					const int32 StartV = FMath::Clamp(static_cast<int32>(Sec.BaseVertexIndex), 0, NumVerts);
					const int32 EndV = FMath::Clamp(static_cast<int32>(Sec.BaseVertexIndex + Sec.NumVertices), 0, NumVerts);
					for (int32 v = StartV; v < EndV; ++v)
					{
						OutExcludedMask[v] = true;
					}
					bAnyExcluded = true;
				}
			}
			if (!bAnyExcluded)
			{
				OutExcludedMask.Empty();
			}
			return bAnyExcluded;
		}
		if (const UStaticMeshComponent* StaticComp = Cast<UStaticMeshComponent>(Comp))
		{
			const UStaticMesh* SM = StaticComp->GetStaticMesh();
			if (!IsValid(SM) || !SM->GetRenderData() || SM->GetRenderData()->LODResources.Num() == 0)
			{
				return false;
			}
			const int32 LodIdx = FMath::Clamp(ActiveLod, 0, SM->GetRenderData()->LODResources.Num() - 1);
			const FStaticMeshLODResources& LodRes = SM->GetRenderData()->LODResources[LodIdx];
			const int32 NumVerts = static_cast<int32>(LodRes.VertexBuffers.PositionVertexBuffer.GetNumVertices());
			if (NumVerts <= 0)
			{
				return false;
			}
			const FIndexArrayView IdxView = LodRes.IndexBuffer.GetArrayView();
			const TArray<FStaticMaterial>& StaticMats = SM->GetStaticMaterials();
			TBitArray<> ExcludedVerts(false, NumVerts);
			TBitArray<> VisibleVerts(false, NumVerts);
			bool bAnyExcludedSection = false;
			for (const FStaticMeshSection& Sec : LodRes.Sections)
			{
				const int32 MatSlotIdx = Sec.MaterialIndex;
				FString CombinedName;
				if (StaticMats.IsValidIndex(MatSlotIdx))
				{
					CombinedName += StaticMats[MatSlotIdx].MaterialSlotName.ToString();
					CombinedName += TEXT(" ");
				}
				const UMaterialInterface* ActiveMat = StaticComp->GetMaterial(MatSlotIdx);
				if (!ActiveMat && StaticMats.IsValidIndex(MatSlotIdx))
				{
					ActiveMat = StaticMats[MatSlotIdx].MaterialInterface;
				}
				if (ActiveMat)
				{
					CombinedName += ActiveMat->GetName();
				}
				const bool bExcl = IsExcludedMetaHumanInternalSlotName(CombinedName, bIsCompanionFaceMesh);
				bAnyExcludedSection |= bExcl;
				const uint32 IdxCount = Sec.NumTriangles * 3u;
				for (uint32 k = 0; k < IdxCount; ++k)
				{
					const uint32 IndexPos = Sec.FirstIndex + k;
					if (IndexPos >= static_cast<uint32>(IdxView.Num())) break;
					const int32 VIdx = static_cast<int32>(IdxView[IndexPos]);
					if (VIdx >= 0 && VIdx < NumVerts)
					{
						if (bExcl) ExcludedVerts[VIdx] = true;
						else VisibleVerts[VIdx] = true;
					}
				}
			}
			if (!bAnyExcludedSection)
			{
				return false;
			}
			OutExcludedMask.Init(false, NumVerts);
			bool bAnyFinalExcluded = false;
			for (int32 v = 0; v < NumVerts; ++v)
			{
				if (ExcludedVerts[v] && !VisibleVerts[v])
				{
					OutExcludedMask[v] = true;
					bAnyFinalExcluded = true;
				}
			}
			if (!bAnyFinalExcluded)
			{
				OutExcludedMask.Empty();
			}
			return bAnyFinalExcluded;
		}
		return false;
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
			// Zero-link AnimBP CopyPoseFromMesh / IKRetarget body lookup (catches modular Chaos Cloth garments
			// copying pose from a body component named "Mesh"/"CharacterMesh0" without collision sources attached yet).
			if (USkeletalMeshComponent* AnimSrc = OpticsSharedInternal::FindDirectAnimBpSourceComp(Skel, Skel->GetWorld());
				IsValid(AnimSrc) && AnimSrc != GarmentComponent &&
				AnimSrc->GetOwner() == Skel->GetOwner() &&
				AnimSrc->IsVisible() &&
				!AnimSrc->ComponentHasTag(TEXT("PP_Internal_IKRetargetSource")) &&
				AnimSrc->GetSkeletalMeshAsset() != nullptr &&
				AnimSrc->GetSkeletalMeshAsset()->GetMeshClothingAssets().Num() == 0)
			{
				return AnimSrc;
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
			return OpticsSharedInternal::IsValidSkelDriverComp(Cand, BodyWorld);
		};
		auto ChaseSkinnedLeaderToSkel = [&](USkeletalMeshComponent* StartComp, const TSet<const USkeletalMeshComponent*>& VisitedSet) -> USkeletalMeshComponent*
		{
			if (!IsValid(StartComp)) return nullptr;
			USkinnedMeshComponent* CurSkinned = StartComp->LeaderPoseComponent.Get();
			TSet<const USkinnedMeshComponent*> LocalSeen;
			LocalSeen.Add(StartComp);
			for (int32 LeaderHop = 0; LeaderHop < 8 && IsValid(CurSkinned); ++LeaderHop)
			{
				if (LocalSeen.Contains(CurSkinned)) break;
				LocalSeen.Add(CurSkinned);
				if (USkeletalMeshComponent* LeaderSkel = Cast<USkeletalMeshComponent>(CurSkinned))
				{
					if (IsValidDriverComp(LeaderSkel) && !VisitedSet.Contains(LeaderSkel))
					{
						return LeaderSkel;
					}
					break;
				}
				CurSkinned = CurSkinned->LeaderPoseComponent.Get();
			}
			return nullptr;
		};

		// Transitively chase LeaderPoseComponent + AnimBP IKRetarget/CopyPoseFromMesh chains from BodyComp upward
		// (cycle-guarded, max 8 hops) so multi-hop rigs (e.g. Garment -> CopyPose Body -> IKRetarget RootDriver)
		// capture ALL intermediate AnimBPs even when OptionalExplicitDriver is passed!
		TSet<const USkeletalMeshComponent*> Visited;
		TArray<USkeletalMeshComponent*, TInlineAllocator<8>> DownstreamToUpstreamIntermediates;
		const bool bHasExplicitDriver = IsValidDriverComp(OptionalExplicitDriver) && OptionalExplicitDriver != BodyComp;

		USkeletalMeshComponent* Cur = BodyComp;
		bool bReachedExplicitAlongBodyChain = false;
		for (int32 Hop = 0; Hop < 8 && IsValid(Cur); ++Hop)
		{
			if (bHasExplicitDriver && Cur == OptionalExplicitDriver)
			{
				bReachedExplicitAlongBodyChain = true;
				break;
			}
			Visited.Add(Cur);
			// Chase any LeaderPoseComponent chain first (UE 5.9 skips SingleNode eval on followers!)
			if (USkeletalMeshComponent* Leader = ChaseSkinnedLeaderToSkel(Cur, Visited))
			{
				Cur = Leader;
				continue;
			}
			USkeletalMeshComponent* UpstreamSrc = OpticsSharedInternal::FindDirectAnimBpSourceComp(Cur, BodyWorld);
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

		if (bHasExplicitDriver)
		{
			// If BodyComp's own upstream walk ended at an intermediate same-owner AnimBP (e.g. Garment -> CopyPose Body
			// where Body uses a non-reflected custom C++ driver fed by OptionalExplicitDriver), retain Body as an intermediate!
			if (!bReachedExplicitAlongBodyChain && IsValid(Cur) && Cur != BodyComp && Cur != OptionalExplicitDriver &&
				Cur->GetOwner() == BodyComp->GetOwner() &&
				(Cur->GetAnimationMode() == EAnimationMode::AnimationBlueprint || Cur->GetPostProcessInstance() != nullptr))
			{
				DownstreamToUpstreamIntermediates.AddUnique(Cur);
			}
			// Continue chasing upstream from OptionalExplicitDriver using a fresh visited set when BodyComp's walk
			// didn't already reach OptionalExplicitDriver so shared ancestors (e.g. Garment->Body->Root & AltMid->Root)
			// still resolve cleanly to Root without halting prematurely at AltMid!
			TSet<const USkeletalMeshComponent*> ExplicitVisited;
			ExplicitVisited.Add(BodyComp);
			TArray<USkeletalMeshComponent*, TInlineAllocator<8>> ExplicitDownstreamToUpstream;
			Cur = OptionalExplicitDriver;
			for (int32 Hop = 0; Hop < 8 && IsValid(Cur); ++Hop)
			{
				ExplicitVisited.Add(Cur);
				if (USkeletalMeshComponent* Leader = ChaseSkinnedLeaderToSkel(Cur, ExplicitVisited))
				{
					Cur = Leader;
					continue;
				}
				USkeletalMeshComponent* UpstreamSrc = OpticsSharedInternal::FindDirectAnimBpSourceComp(Cur, BodyWorld);
				if (IsValidDriverComp(UpstreamSrc) && !ExplicitVisited.Contains(UpstreamSrc))
				{
					if (Cur != BodyComp)
					{
						ExplicitDownstreamToUpstream.AddUnique(Cur);
					}
					Cur = UpstreamSrc;
					continue;
				}
				break;
			}
			// Append upstream-of-explicit intermediates AFTER body-to-explicit intermediates so reversing emits
			// strict upstream-to-downstream order: Root -> ExplicitInterms -> BodyInterms -> BodyComp.
			for (USkeletalMeshComponent* ExpIC : ExplicitDownstreamToUpstream)
			{
				DownstreamToUpstreamIntermediates.Remove(ExpIC);
				DownstreamToUpstreamIntermediates.Add(ExpIC);
			}
		}

		if (OutIntermediateAnimComps && DownstreamToUpstreamIntermediates.Num() > 0)
		{
			// Reverse to upstream-to-downstream tick order: RootDriver -> Interm[0] -> ... -> BodyComp
			for (int32 i = DownstreamToUpstreamIntermediates.Num() - 1; i >= 0; --i)
			{
				if (DownstreamToUpstreamIntermediates[i] != Cur && DownstreamToUpstreamIntermediates[i] != BodyComp)
				{
					OutIntermediateAnimComps->AddUnique(DownstreamToUpstreamIntermediates[i]);
				}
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
			// In game/PIE worlds require BeginPlay(); in Editor worlds require bTickInEditor OR a native C++
			// component whose CDO explicitly sets bTickInEditor=true (handling saved .umap instances that
			// carried stale serialized bTickInEditor=false while never invoking uninitialized Blueprint ReceiveTick!).
			const UActorComponent* CdoComp = Cast<UActorComponent>(Cls->GetDefaultObject());
			const bool bNativeCdoTicksInEditor = Cls->IsNative() && (CdoComp != nullptr) && CdoComp->bTickInEditor;
			if (bIsGameWorld ? !Comp->HasBegunPlay() : (!Comp->bTickInEditor && !bNativeCdoTicksInEditor))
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

	FScopedChaosClothSimInEditorGuard::FScopedChaosClothSimInEditorGuard(USkinnedMeshComponent* InComp)
	{
		Attach(InComp);
	}

	FScopedChaosClothSimInEditorGuard::~FScopedChaosClothSimInEditorGuard()
	{
		Restore();
	}

	FScopedChaosClothSimInEditorGuard::FScopedChaosClothSimInEditorGuard(FScopedChaosClothSimInEditorGuard&& Other) noexcept
		: WeakComp(Other.WeakComp)
		, bAttached(Other.bAttached)
		, bPrevSimInEditor(Other.bPrevSimInEditor)
		, bChangedSimInEditor(Other.bChangedSimInEditor)
	{
		Other.bAttached = false;
		Other.bChangedSimInEditor = false;
		Other.WeakComp.Reset();
	}

	FScopedChaosClothSimInEditorGuard& FScopedChaosClothSimInEditorGuard::operator=(FScopedChaosClothSimInEditorGuard&& Other) noexcept
	{
		if (this != &Other)
		{
			Restore();
			WeakComp = Other.WeakComp;
			bAttached = Other.bAttached;
			bPrevSimInEditor = Other.bPrevSimInEditor;
			bChangedSimInEditor = Other.bChangedSimInEditor;
			Other.bAttached = false;
			Other.bChangedSimInEditor = false;
			Other.WeakComp.Reset();
		}
		return *this;
	}

	void FScopedChaosClothSimInEditorGuard::Attach(USkinnedMeshComponent* InComp)
	{
		Restore();
		if (!IsValid(InComp) || !IsChaosClothComponent(InComp))
		{
			return;
		}
		UWorld* CompWorld = InComp->GetWorld();
		if (CompWorld != nullptr && CompWorld->IsGameWorld())
		{
			return;
		}
		// UE 5.9 UChaosClothComponent::bSimulateInEditor is a UPROPERTY (Getter = GetSimulateInEditor is NOT a UFUNCTION),
		// while SetSimulateInEditor(bool) IS a UFUNCTION that also updates bTickInEditor (ClothComponent.cpp:820-827).
		bool bPrev = false;
		bool bReadPrev = false;
		if (const FBoolProperty* SimProp = CastField<FBoolProperty>(InComp->GetClass()->FindPropertyByName(TEXT("bSimulateInEditor"))))
		{
			bPrev = SimProp->GetPropertyValue_InContainer(InComp);
			bReadPrev = true;
		}
		else
		{
			bReadPrev = OpticsSharedInternal::CallChaosZeroArgBoolGetter(InComp, TEXT("GetSimulateInEditor"), bPrev);
		}
		if (bReadPrev)
		{
			WeakComp = InComp;
			bAttached = true;
			bPrevSimInEditor = bPrev;
			bChangedSimInEditor = !bPrev;
			if (!bPrev)
			{
				OpticsSharedInternal::CallChaosOneBoolSetter(InComp, TEXT("SetSimulateInEditor"), true);
			}
		}
	}

	void FScopedChaosClothSimInEditorGuard::Restore()
	{
		if (!bAttached)
		{
			return;
		}
		bAttached = false;
		if (bChangedSimInEditor)
		{
			if (USkinnedMeshComponent* LiveComp = WeakComp.Get(); IsValid(LiveComp))
			{
				OpticsSharedInternal::CallChaosOneBoolSetter(LiveComp, TEXT("SetSimulateInEditor"), bPrevSimInEditor);
			}
		}
		bChangedSimInEditor = false;
		WeakComp.Reset();
	}

	bool StepChaosClothComponentSync(USkinnedMeshComponent* Comp, float SubDt)
	{
		if (!IsValid(Comp) || !Comp->IsRegistered() || !IsChaosClothComponent(Comp) || SubDt <= 0.0f)
		{
			return false;
		}
		TWeakObjectPtr<USkinnedMeshComponent> WeakComp(Comp);
		FScopedChaosClothSimInEditorGuard EditorSimGuard(Comp);
		FScopedIntCVarOverrides SyncScope(/*bInFlushBeforeAndAfter=*/false);
		SyncScope.OverrideInt(TEXT("p.ChaosCloth.UseTimeStepSmoothing"), 0);
		SyncScope.OverrideInt(TEXT("p.ClothPhysics.WaitForParallelClothTask"), 1);
		static_cast<UActorComponent*>(Comp)->TickComponent(SubDt, LEVELTICK_All, &Comp->PrimaryComponentTick);
		if (USkinnedMeshComponent* LiveComp = WeakComp.Get(); IsValid(LiveComp))
		{
			LiveComp->MarkRenderDynamicDataDirty();
		}
		return true;
	}

	void SortComponentsBodyFaceFirst(TArray<UPrimitiveComponent*>& InOutComps)
	{
		const int32 N = InOutComps.Num();
		if (N <= 1)
		{
			return;
		}

		// Compute base semantic priority (used to tie-break independent components with zero unmet dependencies):
		//   0: Body / Face / Head / Torso / Skin skinned mesh (regardless of MLDeformer or translucent eye slots)
		//   1: Other non-garment opaque skinned mesh
		//   2: Non-garment skinned mesh with MeshDeformer / mixed translucent slots, or opaque non-skinned prop
		//   3: Garments, UChaosClothComponent, Groom, or purely translucent overlays
		//   4: Null / invalid entries
		auto ComputeBaseRank = [](const UPrimitiveComponent* Prim) -> int32
		{
			if (!IsValid(Prim)) return 4;
			if (IsChaosClothComponent(Prim)) return 3;
			const FString ClsLow = Prim->GetClass() ? Prim->GetClass()->GetName().ToLower() : FString();
			if (ClsLow.Contains(TEXT("groom"))) return 3;
			if (const USkinnedMeshComponent* Sk = Cast<USkinnedMeshComponent>(Prim))
			{
				const USkeletalMeshComponent* Skel = Cast<USkeletalMeshComponent>(Sk);
				const bool bHasClothingAssets = (Skel && Skel->GetSkeletalMeshAsset() &&
					Skel->GetSkeletalMeshAsset()->GetMeshClothingAssets().Num() > 0);
				FString Low = Sk->GetName().ToLower();
				if (const USkinnedAsset* SkAsset = Sk->GetSkinnedAsset())
				{
					Low += TEXT(" ");
					Low += SkAsset->GetName().ToLower();
				}
				const bool bLooksLikeGarment = bHasClothingAssets ||
					Low.Contains(TEXT("cloth")) || Low.Contains(TEXT("garment")) ||
					Low.Contains(TEXT("outfit")) || Low.Contains(TEXT("tunic")) ||
					Low.Contains(TEXT("dress")) || Low.Contains(TEXT("shirt")) ||
					Low.Contains(TEXT("skirt")) || Low.Contains(TEXT("pants")) ||
					Low.Contains(TEXT("jacket")) || Low.Contains(TEXT("coat")) ||
					Low.Contains(TEXT("cloak")) || Low.Contains(TEXT("cape")) ||
					Low.Contains(TEXT("armor")) || Low.Contains(TEXT("belt")) ||
					Low.Contains(TEXT("robe")) || Low.Contains(TEXT("bodice")) ||
					Low.Contains(TEXT("sleeve")) || Low.Contains(TEXT("hood"));
				if (bLooksLikeGarment || IsComponentPurelyTranslucentMaterial(Prim)) return 3;
				const bool bLooksLikeBodyOrFace =
					HasAlphaToken(Low, TEXT("body")) || HasAlphaToken(Low, TEXT("face")) ||
					HasAlphaToken(Low, TEXT("head")) || HasAlphaToken(Low, TEXT("torso")) ||
					HasAlphaToken(Low, TEXT("skin"));
				if (bLooksLikeBodyOrFace) return 0;
				if (Sk->HasMeshDeformer() || DoesComponentUseAnyTranslucentMaterial(Prim)) return 2;
				return 1;
			}
			if (DoesComponentUseAnyTranslucentMaterial(Prim)) return 3;
			return 2;
		};

		TArray<int32> BaseRanks;
		BaseRanks.SetNumUninitialized(N);
		TMap<const UPrimitiveComponent*, TArray<int32, TInlineAllocator<1>>> CompToIndices;
		CompToIndices.Reserve(N);
		for (int32 i = 0; i < N; ++i)
		{
			BaseRanks[i] = ComputeBaseRank(InOutComps[i]);
			if (IsValid(InOutComps[i]))
			{
				CompToIndices.FindOrAdd(InOutComps[i]).Add(i);
			}
		}

		// Build directed dependency graph: DriverIdx -> DependentIdx whenever Dependent references Driver
		// via LeaderPoseComponent, GetClothCollisionSources(), AnimBP CopyPoseFromMesh/IKRetarget, or
		// FindCompanionBodySkinnedComponent. Topological sort guarantees every driver/body (and multi-layer
		// inner garment like Body -> InnerTunic -> Belt) dispatches strictly BEFORE its dependents!
		TArray<TArray<int32, TInlineAllocator<4>>> Dependents;
		Dependents.SetNum(N);
		TArray<int32> InDegree;
		InDegree.Init(0, N);

		auto AddDriverEdge = [&](const UPrimitiveComponent* DriverPrim, int32 DepIdx)
		{
			if (!IsValid(DriverPrim) || DriverPrim == InOutComps[DepIdx]) return;
			if (const auto* DriverIndices = CompToIndices.Find(DriverPrim))
			{
				for (int32 DrvIdx : *DriverIndices)
				{
					if (DrvIdx != DepIdx && !Dependents[DrvIdx].Contains(DepIdx))
					{
						Dependents[DrvIdx].Add(DepIdx);
						++InDegree[DepIdx];
					}
				}
			}
		};

		for (int32 i = 0; i < N; ++i)
		{
			UPrimitiveComponent* Prim = InOutComps[i];
			if (!IsValid(Prim)) continue;
			if (const USkinnedMeshComponent* Sk = Cast<USkinnedMeshComponent>(Prim))
			{
				USkinnedMeshComponent* CurLeader = Sk->LeaderPoseComponent.Get();
				TSet<const USkinnedMeshComponent*> SeenLeaders;
				SeenLeaders.Add(Sk);
				for (int32 Hop = 0; Hop < 8 && IsValid(CurLeader); ++Hop)
				{
					if (SeenLeaders.Contains(CurLeader)) break;
					SeenLeaders.Add(CurLeader);
					if (CompToIndices.Contains(CurLeader))
					{
						AddDriverEdge(CurLeader, i);
						break; // Direct in-list leader suffices; transitive edges follow from CurLeader's own entry.
					}
					CurLeader = CurLeader->LeaderPoseComponent.Get();
				}
				if (const USkeletalMeshComponent* Skel = Cast<USkeletalMeshComponent>(Sk))
				{
					for (const FClothCollisionSource& Src : Skel->GetClothCollisionSources())
					{
						AddDriverEdge(Src.SourceComponent.Get(), i);
					}
					AddDriverEdge(OpticsSharedInternal::FindDirectAnimBpSourceComp(Skel, Skel->GetWorld()), i);
				}
				AddDriverEdge(FindCompanionBodySkinnedComponent(Prim), i);
			}
		}

		// Deterministic priority-queue Kahn's topological sort breaking ties stably by (BaseRank, OriginalIndex).
		TArray<bool> Emitted;
		Emitted.Init(false, N);
		TArray<UPrimitiveComponent*> Sorted;
		Sorted.Reserve(N);

		for (int32 Step = 0; Step < N; ++Step)
		{
			int32 BestIdx = INDEX_NONE;
			for (int32 i = 0; i < N; ++i)
			{
				if (Emitted[i] || InDegree[i] != 0) continue;
				if (BestIdx == INDEX_NONE || BaseRanks[i] < BaseRanks[BestIdx])
				{
					BestIdx = i;
				}
			}
			if (BestIdx == INDEX_NONE)
			{
				// Cycle fallback: pick lowest (BaseRank, OriginalIndex) among remaining nodes.
				for (int32 i = 0; i < N; ++i)
				{
					if (Emitted[i]) continue;
					if (BestIdx == INDEX_NONE || BaseRanks[i] < BaseRanks[BestIdx])
					{
						BestIdx = i;
					}
				}
			}
			Emitted[BestIdx] = true;
			Sorted.Add(InOutComps[BestIdx]);
			for (int32 DepIdx : Dependents[BestIdx])
			{
				if (!Emitted[DepIdx] && InDegree[DepIdx] > 0)
				{
					--InDegree[DepIdx];
				}
			}
		}

		InOutComps = MoveTemp(Sorted);
	}

	void ResetClothSimulationAfterPoseRestore(
		USkinnedMeshComponent* Comp,
		float SettleDt)
	{
		if (!IsValid(Comp) || !Comp->IsRegistered())
		{
			return;
		}
		TWeakObjectPtr<USkinnedMeshComponent> WeakComp(Comp);
		if (USkeletalMeshComponent* SkelC = Cast<USkeletalMeshComponent>(Comp))
		{
			if (SkelC->bDisableClothSimulation || SkelC->GetClothingSimulationInteractor() == nullptr)
			{
				return;
			}
			SkelC->WaitForExistingParallelClothSimulation_GameThread();
			SkelC->ForceClothNextUpdateTeleportAndReset();
			const bool bPrevWait = (SkelC->bWaitForParallelClothTask != 0);
			const bool bPrevClothInEd = GetSkelUpdateClothInEditor(SkelC);
			const EVisibilityBasedAnimTickOption PrevVisTick = SkelC->VisibilityBasedAnimTickOption;
			FScopedIntCVarOverrides SyncScope(/*bInFlushBeforeAndAfter=*/false);
			SyncScope.OverrideInt(TEXT("p.ChaosCloth.UseTimeStepSmoothing"), 0);
			SyncScope.OverrideInt(TEXT("p.ClothPhysics.WaitForParallelClothTask"), 0);
			SkelC->bWaitForParallelClothTask = false;
			SkelC->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
			SetSkelUpdateClothInEditor(SkelC, true);
			const float SafeDt = FMath::Clamp(SettleDt, 1.0f / 240.0f, 1.0f / 30.0f);
			SkelC->TickClothing(SafeDt, SkelC->ClothTickFunction);
			if (USkeletalMeshComponent* SkelAfter = Cast<USkeletalMeshComponent>(WeakComp.Get()); IsValid(SkelAfter))
			{
				SkelAfter->WaitForExistingParallelClothSimulation_GameThread();
				SkelAfter->bWaitForParallelClothTask = bPrevWait;
				SkelAfter->VisibilityBasedAnimTickOption = PrevVisTick;
				SetSkelUpdateClothInEditor(SkelAfter, bPrevClothInEd);
				SkelAfter->MarkRenderDynamicDataDirty();
			}
			return;
		}
		if (IsChaosClothComponent(Comp))
		{
			FScopedChaosClothSimInEditorGuard EditorSimGuard(Comp);
			if (UFunction* ResetFn = Comp->FindFunction(TEXT("ForceNextUpdateTeleportAndReset")))
			{
				if (ResetFn->NumParms == 0)
				{
					Comp->ProcessEvent(ResetFn, nullptr);
				}
			}
			if (USkinnedMeshComponent* CompAfter = WeakComp.Get(); IsValid(CompAfter))
			{
				FScopedIntCVarOverrides SyncScope(/*bInFlushBeforeAndAfter=*/false);
				SyncScope.OverrideInt(TEXT("p.ChaosCloth.UseTimeStepSmoothing"), 0);
				SyncScope.OverrideInt(TEXT("p.ClothPhysics.WaitForParallelClothTask"), 1);
				const float SafeDt = FMath::Clamp(SettleDt, 1.0f / 240.0f, 1.0f / 30.0f);
				static_cast<UActorComponent*>(CompAfter)->TickComponent(SafeDt, LEVELTICK_All, &CompAfter->PrimaryComponentTick);
				if (USkinnedMeshComponent* CompAfter2 = WeakComp.Get(); IsValid(CompAfter2))
				{
					CompAfter2->MarkRenderDynamicDataDirty();
				}
			}
		}
	}

	void ResetActorClothSimulationsAfterPoseRestore(
		AActor* OwnerActor,
		USkinnedMeshComponent* FallbackComp,
		float SettleDt)
	{
		if (IsValid(OwnerActor))
		{
			TArray<UPrimitiveComponent*> OwnerPrims;
			CollectActorHierarchyPrimitiveComponents(OwnerActor, OwnerPrims, /*bIncludeAttachedChildActors=*/true);
			TArray<TWeakObjectPtr<USkinnedMeshComponent>> WeakSkinnedList;
			WeakSkinnedList.Reserve(OwnerPrims.Num());
			for (UPrimitiveComponent* OP : OwnerPrims)
			{
				if (USkinnedMeshComponent* OSk = Cast<USkinnedMeshComponent>(OP); IsValid(OSk))
				{
					WeakSkinnedList.Add(OSk);
				}
			}
			for (const TWeakObjectPtr<USkinnedMeshComponent>& WeakSk : WeakSkinnedList)
			{
				if (USkinnedMeshComponent* LiveSk = WeakSk.Get(); IsValid(LiveSk))
				{
					ResetClothSimulationAfterPoseRestore(LiveSk, SettleDt);
				}
			}
			return;
		}
		if (IsValid(FallbackComp))
		{
			ResetClothSimulationAfterPoseRestore(FallbackComp, SettleDt);
		}
	}

	bool ResolveAnatomicalBustRegion(
		const USkinnedMeshComponent* BodySkinned,
		const FActualGpuMeshReadbackData& BodyGeom,
		const FActualGpuMeshReadbackData* OptionalFaceGeom,
		const FIntrinsicCharacterFrame& Frame,
		FAnatomicalBustRegion& OutRegion)
	{
		OutRegion = FAnatomicalBustRegion();
		if (BodyGeom.WorldPositions.Num() == 0)
		{
			return false;
		}

		const FVector Origin = Frame.Origin;
		const FVector UpAxis = Frame.UpAxis.GetSafeNormal();
		const FVector LeftAxis = Frame.LeftAxis.GetSafeNormal();
		const FVector FwdAxis = Frame.FwdAxis.GetSafeNormal();
		if (UpAxis.IsNearlyZero() || LeftAxis.IsNearlyZero() || FwdAxis.IsNearlyZero())
		{
			return false;
		}

		double MinBodyUp = DBL_MAX, MaxBodyUp = -DBL_MAX;
		double MinBodyLat = DBL_MAX, MaxBodyLat = -DBL_MAX;
		auto AccumGeom = [&](const FActualGpuMeshReadbackData& G)
		{
			for (int32 i = 0; i < G.WorldPositions.Num(); ++i)
			{
				if (G.ValidSectionVertexMask.IsValidIndex(i) && !G.ValidSectionVertexMask[i]) continue;
				const FVector& P = G.WorldPositions[i];
				if (P.ContainsNaN()) continue;
				const FVector Rel = P - Origin;
				const double U = FVector::DotProduct(Rel, UpAxis);
				const double L = FVector::DotProduct(Rel, LeftAxis);
				MinBodyUp = FMath::Min(MinBodyUp, U);
				MaxBodyUp = FMath::Max(MaxBodyUp, U);
				MinBodyLat = FMath::Min(MinBodyLat, L);
				MaxBodyLat = FMath::Max(MaxBodyLat, L);
			}
		};
		AccumGeom(BodyGeom);
		if (OptionalFaceGeom && OptionalFaceGeom->WorldPositions.Num() > 0)
		{
			AccumGeom(*OptionalFaceGeom);
		}
		if (MinBodyUp >= MaxBodyUp)
		{
			return false;
		}

		const double BodyHeightUp = FMath::Max(MaxBodyUp - MinBodyUp, 20.0);
		const double BodyLatSpan = FMath::Max(MaxBodyLat - MinBodyLat, 16.0);
		OutRegion.TorsoHalfWidthCm = FMath::Clamp(BodyLatSpan * 0.28, 11.0, 22.0);
		OutRegion.CollarUp = MinBodyUp + BodyHeightUp * 0.77;
		OutRegion.UnderbustUp = MinBodyUp + BodyHeightUp * 0.58;
		OutRegion.BustApexUp = MinBodyUp + BodyHeightUp * 0.68;
		OutRegion.BustBandMinUp = OutRegion.UnderbustUp;
		OutRegion.BustBandMaxUp = MinBodyUp + BodyHeightUp * 0.76;
		OutRegion.PelvisUp = MinBodyUp + BodyHeightUp * 0.50;
		OutRegion.ClavicleUp = MinBodyUp + BodyHeightUp * 0.80;
		OutRegion.TorsoSpanCm = FMath::Max(OutRegion.ClavicleUp - OutRegion.PelvisUp, 20.0);

		if (IsValid(BodySkinned))
		{
			FHumanoidSkeletonLandmarks LM;
			ResolveHumanoidSkeletonLandmarks(BodySkinned, LM, /*bAllowRefPoseFallback=*/true);
			if (LM.bHasPelvis)
			{
				const double PelvisUp = FVector::DotProduct(LM.PelvisLoc - Origin, UpAxis);
				double ClavUp = DBL_MAX;
				bool bHasUpper = false;
				if (LM.bHasClavicles)
				{
					ClavUp = FVector::DotProduct(0.5 * (LM.ClavicleLLoc + LM.ClavicleRLoc) - Origin, UpAxis);
					bHasUpper = true;
					const double ClavSpan = FMath::Abs(FVector::DotProduct(LM.ClavicleLLoc - LM.ClavicleRLoc, LeftAxis));
					if (ClavSpan > 6.0)
					{
						OutRegion.TorsoHalfWidthCm = FMath::Clamp(ClavSpan * 0.72, 11.0, 22.0);
					}
				}
				else if (LM.bHasNeck)
				{
					ClavUp = FVector::DotProduct(LM.NeckLoc - Origin, UpAxis) - 3.0;
					bHasUpper = true;
				}
				// Also refine torso half-width using upperarm_l/r when available (exact shoulder half-span!)
				FVector ArmL = FVector::ZeroVector, ArmR = FVector::ZeroVector;
				const bool bGotArmL = TryGetValidBoneWorldLocation(BodySkinned, TEXT("upperarm_l"), ArmL, true) ||
					TryGetValidBoneWorldLocation(BodySkinned, TEXT("LeftArm"), ArmL, true) ||
					TryGetValidBoneWorldLocation(BodySkinned, TEXT("mixamorig:LeftArm"), ArmL, true);
				const bool bGotArmR = TryGetValidBoneWorldLocation(BodySkinned, TEXT("upperarm_r"), ArmR, true) ||
					TryGetValidBoneWorldLocation(BodySkinned, TEXT("RightArm"), ArmR, true) ||
					TryGetValidBoneWorldLocation(BodySkinned, TEXT("mixamorig:RightArm"), ArmR, true);
				if (bGotArmL && bGotArmR)
				{
					const double ArmSpan = FMath::Abs(FVector::DotProduct(ArmL - ArmR, LeftAxis));
					if (ArmSpan > 16.0)
					{
						OutRegion.TorsoHalfWidthCm = FMath::Clamp(ArmSpan * 0.50, 11.0, 22.0);
					}
					if (!bHasUpper)
					{
						ClavUp = FVector::DotProduct(0.5 * (ArmL + ArmR) - Origin, UpAxis);
						bHasUpper = true;
					}
				}

				if (bHasUpper)
				{
					const double TorsoSpan = ClavUp - PelvisUp;
					if (TorsoSpan > 10.0)
					{
						OutRegion.bDerivedFromSkeleton = true;
						OutRegion.PelvisUp = PelvisUp;
						OutRegion.ClavicleUp = ClavUp;
						OutRegion.TorsoSpanCm = TorsoSpan;
						OutRegion.CollarUp = ClavUp - TorsoSpan * 0.04;
						OutRegion.UnderbustUp = PelvisUp + TorsoSpan * 0.44;
						OutRegion.BustApexUp = PelvisUp + TorsoSpan * 0.62;
						OutRegion.BustBandMinUp = OutRegion.UnderbustUp;
						OutRegion.BustBandMaxUp = FMath::Max(OutRegion.BustApexUp + (OutRegion.CollarUp - OutRegion.UnderbustUp) * 0.40, OutRegion.UnderbustUp + 6.0);
					}
				}
			}
		}

		// Scan BodyGeom within the verified [BustBandMinUp .. BustBandMaxUp] window to locate exact bilateral
		// anterior breast apexes (immune to arms/hips/headless truncation!)
		double SternumFwd = -DBL_MAX;
		double LatPeakFwd = -DBL_MAX;
		double LeftFwd = -DBL_MAX, LeftUp = OutRegion.BustApexUp, LeftLat = 8.0;
		double RightFwd = -DBL_MAX, RightUp = OutRegion.BustApexUp, RightLat = -8.0;
		for (int32 i = 0; i < BodyGeom.WorldPositions.Num(); ++i)
		{
			if (BodyGeom.ValidSectionVertexMask.IsValidIndex(i) && !BodyGeom.ValidSectionVertexMask[i]) continue;
			const FVector& P = BodyGeom.WorldPositions[i];
			if (P.ContainsNaN()) continue;
			const FVector Rel = P - Origin;
			const double U = FVector::DotProduct(Rel, UpAxis);
			if (U < OutRegion.BustBandMinUp || U > OutRegion.BustBandMaxUp) continue;
			const double F = FVector::DotProduct(Rel, FwdAxis);
			if (F <= 0.0) continue;
			const double L = FVector::DotProduct(Rel, LeftAxis);
			const double LA = FMath::Abs(L);
			if (LA <= OutRegion.TorsoHalfWidthCm * 0.14)
			{
				SternumFwd = FMath::Max(SternumFwd, F);
			}
			else if (LA >= OutRegion.TorsoHalfWidthCm * 0.18 && LA <= OutRegion.TorsoHalfWidthCm * 0.78)
			{
				LatPeakFwd = FMath::Max(LatPeakFwd, F);
				if (L > 0.0 && F > LeftFwd)
				{
					LeftFwd = F;
					LeftUp = U;
					LeftLat = L;
				}
				else if (L < 0.0 && F > RightFwd)
				{
					RightFwd = F;
					RightUp = U;
					RightLat = L;
				}
			}
		}

		if (SternumFwd > -DBL_MAX * 0.5)
		{
			OutRegion.BodySternumFwd = SternumFwd;
		}
		if (LatPeakFwd > -DBL_MAX * 0.5 && SternumFwd > -DBL_MAX * 0.5)
		{
			OutRegion.BodyBustProminenceMm = static_cast<float>(FMath::Max(0.0, (LatPeakFwd - SternumFwd) * 10.0));
		}
		if (LeftFwd > -DBL_MAX * 0.5 && RightFwd > -DBL_MAX * 0.5)
		{
			OutRegion.LeftApexUp = LeftUp;
			OutRegion.LeftApexLat = LeftLat;
			OutRegion.LeftApexFwd = LeftFwd;
			OutRegion.RightApexUp = RightUp;
			OutRegion.RightApexLat = RightLat;
			OutRegion.RightApexFwd = RightFwd;
			OutRegion.BustApexUp = 0.5 * (LeftUp + RightUp);
			OutRegion.BustApexLatHalfSepCm = FMath::Clamp(0.5 * (LeftLat - RightLat), 4.5, 14.0);
			OutRegion.bHasBilateralApex = (OutRegion.BodyBustProminenceMm >= 12.0f);
		}
		else
		{
			OutRegion.BustApexLatHalfSepCm = FMath::Clamp(OutRegion.TorsoHalfWidthCm * 0.50, 5.0, 12.5);
		}
		OutRegion.BustApexCapRadiusCm = FMath::Clamp((OutRegion.BustBandMaxUp - OutRegion.UnderbustUp) * 0.28, 1.8, 4.5);
		OutRegion.bValid = true;
		return true;
	}

	// -------------------------------------------------------------------------
	// 5. Structured Offender Sorting & Machine-Readable SummaryJson Serialization
	// -------------------------------------------------------------------------

	void PushBoundedOpticsOffender(
		TArray<FOpticsVertexOffender>& InOutOffenders,
		FOpticsVertexOffender&& Candidate,
		int32 MaxBuffer)
	{
		const int32 SafeMax = FMath::Clamp(MaxBuffer, 1, 256);
		if (InOutOffenders.Num() < SafeMax)
		{
			InOutOffenders.Add(MoveTemp(Candidate));
			return;
		}
		const float CandAbs = FMath::IsFinite(Candidate.SeverityMm) ? FMath::Abs(Candidate.SeverityMm) : 0.0f;
		int32 MinIdx = INDEX_NONE;
		float MinAbs = CandAbs;
		for (int32 i = 0; i < InOutOffenders.Num(); ++i)
		{
			const float CurAbs = FMath::IsFinite(InOutOffenders[i].SeverityMm) ? FMath::Abs(InOutOffenders[i].SeverityMm) : 0.0f;
			if (CurAbs < MinAbs)
			{
				MinAbs = CurAbs;
				MinIdx = i;
			}
		}
		if (MinIdx != INDEX_NONE)
		{
			InOutOffenders[MinIdx] = MoveTemp(Candidate);
		}
	}

	void FinalizeTopOpticsOffenders(
		TArray<FOpticsVertexOffender>& InOutOffenders,
		int32 MaxKeep)
	{
		const int32 SafeKeep = FMath::Clamp(MaxKeep, 0, 128);
		InOutOffenders.Sort([](const FOpticsVertexOffender& A, const FOpticsVertexOffender& B)
		{
			const double AbsA = FMath::IsFinite(A.SeverityMm) ? FMath::Abs(static_cast<double>(A.SeverityMm)) : 0.0;
			const double AbsB = FMath::IsFinite(B.SeverityMm) ? FMath::Abs(static_cast<double>(B.SeverityMm)) : 0.0;
			// Quantized 0.1 um integer bucket enforces strict weak ordering (transitive, no epsilon cycles).
			const int64 QA = FMath::RoundToInt64(FMath::Min(AbsA, 1.0e12) * 10000.0);
			const int64 QB = FMath::RoundToInt64(FMath::Min(AbsB, 1.0e12) * 10000.0);
			if (QA != QB)
			{
				return QA > QB;
			}
			if (A.VertexIndex != B.VertexIndex)
			{
				return A.VertexIndex < B.VertexIndex;
			}
			if (A.FrameIndex != B.FrameIndex)
			{
				return A.FrameIndex < B.FrameIndex;
			}
			return A.IssueType < B.IssueType;
		});
		if (InOutOffenders.Num() > SafeKeep)
		{
			InOutOffenders.SetNum(SafeKeep);
		}
	}

	FString BuildOpticsSummaryJson(
		const TCHAR* LensName,
		bool bPassed,
		const FString& FailureCode,
		const TArray<FString>& FailureCodes,
		TArrayView<const FOpticsJsonMetric> Metrics,
		TArrayView<const FOpticsVertexOffender> TopOffenders,
		int32 MaxOffenders)
	{
		auto SafeNum = [](double V) -> double { return FMath::IsFinite(V) ? V : 0.0; };

		TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
		Root->SetStringField(TEXT("lensName"), LensName ? LensName : TEXT(""));
		Root->SetBoolField(TEXT("passed"), bPassed);
		Root->SetStringField(TEXT("failureCode"), FailureCode.IsEmpty() ? TEXT("NONE") : FailureCode);

		TArray<TSharedPtr<FJsonValue>> CodesArr;
		CodesArr.Reserve(FailureCodes.Num());
		for (const FString& Code : FailureCodes)
		{
			CodesArr.Add(MakeShared<FJsonValueString>(Code));
		}
		Root->SetArrayField(TEXT("failureCodes"), CodesArr);

		for (const FOpticsJsonMetric& M : Metrics)
		{
			if (M.Key.IsEmpty()) continue;
			if (M.ValueKind == 0)
			{
				Root->SetNumberField(M.Key, SafeNum(M.NumberValue));
			}
			else if (M.ValueKind == 1)
			{
				Root->SetStringField(M.Key, M.StringValue);
			}
			else
			{
				Root->SetBoolField(M.Key, M.bBoolValue);
			}
		}

		const int32 EmitCount = FMath::Min(TopOffenders.Num(), FMath::Clamp(MaxOffenders, 0, 128));
		TArray<TSharedPtr<FJsonValue>> OffArr;
		OffArr.Reserve(EmitCount);
		for (int32 i = 0; i < EmitCount; ++i)
		{
			const FOpticsVertexOffender& Off = TopOffenders[i];
			TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
			O->SetNumberField(TEXT("vertexIndex"), Off.VertexIndex);
			O->SetNumberField(TEXT("frameIndex"), Off.FrameIndex);
			O->SetStringField(TEXT("issueType"), Off.IssueType);
			O->SetStringField(TEXT("regionName"), Off.RegionName);
			O->SetStringField(TEXT("boneName"), Off.BoneName);
			TArray<TSharedPtr<FJsonValue>> LocArr;
			LocArr.Add(MakeShared<FJsonValueNumber>(SafeNum(Off.LocationCm.X)));
			LocArr.Add(MakeShared<FJsonValueNumber>(SafeNum(Off.LocationCm.Y)));
			LocArr.Add(MakeShared<FJsonValueNumber>(SafeNum(Off.LocationCm.Z)));
			O->SetArrayField(TEXT("locationCm"), LocArr);
			O->SetNumberField(TEXT("severityMm"), SafeNum(Off.SeverityMm));
			O->SetNumberField(TEXT("secondaryMetricMm"), SafeNum(Off.SecondaryMetricMm));
			O->SetBoolField(TEXT("isBurialRescue"), Off.bIsBurialRescue);
			O->SetStringField(TEXT("detail"), Off.Detail);
			OffArr.Add(MakeShared<FJsonValueObject>(O));
		}
		Root->SetArrayField(TEXT("topOffenders"), OffArr);

		FString OutJson;
		TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer =
			TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&OutJson);
		FJsonSerializer::Serialize(Root, Writer);
		return OutJson;
	}
}

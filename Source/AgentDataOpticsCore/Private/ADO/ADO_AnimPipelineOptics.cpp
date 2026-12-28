// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "ADO/ADO_AnimPipelineOptics.h"

#if ADO_WITH_ANIM_PIPELINE_OPTICS

#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "Animation/AnimBlueprintGeneratedClass.h"
#include "Animation/AnimClassInterface.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimNodeBase.h"
#include "Animation/AnimNode_CustomProperty.h"
#include "Animation/AnimNode_LinkedAnimGraph.h"
#include "Animation/AnimNode_LinkedInputPose.h"
#include "Animation/ExposedValueHandler.h"
#include "Animation/PoseAsset.h"
#include "Animation/Skeleton.h"
#include "BonePose.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "GameFramework/Actor.h"
#include "Misc/MemStack.h"
#include "Misc/ScopeExit.h"
#include "ReferenceSkeleton.h"
#include "UObject/UnrealType.h"

namespace ADO_NS
{
	namespace AnimPipelineOpticsInternal
	{
		static void ComputeRefPoseComponentSpace(const FReferenceSkeleton& RefSkel, TArray<FTransform>& OutCS)
		{
			const TArray<FTransform>& LocalPoses = RefSkel.GetRefBonePose();
			const int32 NumBones = RefSkel.GetNum();
			OutCS.SetNum(NumBones);
			for (int32 b = 0; b < NumBones; ++b)
			{
				const FTransform Local = LocalPoses.IsValidIndex(b) ? LocalPoses[b] : FTransform::Identity;
				const int32 ParentIdx = RefSkel.GetParentIndex(b);
				if (ParentIdx >= 0 && ParentIdx < b)
				{
					OutCS[b] = Local * OutCS[ParentIdx];
				}
				else
				{
					OutCS[b] = Local;
				}
			}
		}

		static bool IsCorrectiveHelperBoneName(const FString& BoneName)
		{
			const FString Low = BoneName.ToLower();
			if (Low.StartsWith(TEXT("pp_"))) return true;
			return Low.Contains(TEXT("_pec_")) ||
				Low.StartsWith(TEXT("pec_")) ||
				Low.Contains(TEXT("latissimus")) ||
				Low.Contains(TEXT("corrective")) ||
				Low.Contains(TEXT("_rbf")) ||
				Low.Contains(TEXT("_helper")) ||
				Low.Contains(TEXT("_Half")) ||
				Low.Contains(TEXT("_fwd_")) ||
				Low.Contains(TEXT("_bck_")) ||
				Low.Contains(TEXT("_in_")) ||
				Low.Contains(TEXT("_out_")) ||
				Low.Contains(TEXT("_up_")) ||
				Low.Contains(TEXT("_dn_"));
		}

		static bool IsPropertyNonZeroOnObject(const FProperty* Prop, const UObject* Obj, FString& OutFormatted)
		{
			OutFormatted.Reset();
			if (!Prop || !Obj) return false;
			const void* ValPtr = Prop->ContainerPtrToValuePtr<void>(Obj);
			if (!ValPtr) return false;

			if (const FBoolProperty* BoolP = CastField<FBoolProperty>(Prop))
			{
				const bool bVal = BoolP->GetPropertyValue(ValPtr);
				OutFormatted = bVal ? TEXT("true") : TEXT("false");
				return bVal;
			}
			if (const FFloatProperty* FloatP = CastField<FFloatProperty>(Prop))
			{
				const float V = FloatP->GetPropertyValue(ValPtr);
				OutFormatted = FString::Printf(TEXT("%.3f"), V);
				return FMath::Abs(V) > 1.0e-4f;
			}
			if (const FDoubleProperty* DblP = CastField<FDoubleProperty>(Prop))
			{
				const double V = DblP->GetPropertyValue(ValPtr);
				OutFormatted = FString::Printf(TEXT("%.3f"), V);
				return FMath::Abs(V) > 1.0e-4;
			}
			if (const FNumericProperty* NumP = CastField<FNumericProperty>(Prop))
			{
				if (NumP->IsInteger())
				{
					const int64 V = NumP->GetSignedIntPropertyValue(ValPtr);
					OutFormatted = FString::Printf(TEXT("%lld"), static_cast<long long>(V));
					return V != 0;
				}
			}
			if (const FStructProperty* StructP = CastField<FStructProperty>(Prop))
			{
				if (StructP->Struct == TBaseStructure<FVector>::Get())
				{
					const FVector& V = *static_cast<const FVector*>(ValPtr);
					OutFormatted = V.ToCompactString();
					return !V.IsNearlyZero(1.0e-4);
				}
				if (StructP->Struct == TBaseStructure<FRotator>::Get())
				{
					const FRotator& R = *static_cast<const FRotator*>(ValPtr);
					OutFormatted = R.ToCompactString();
					return !R.IsNearlyZero(1.0e-4f);
				}
			}
			return false;
		}

		static void ReadFNameArrayProperty(const UStruct* OwnerStruct, const void* ContainerPtr, FName PropName, TArray<FName>& OutNames)
		{
			OutNames.Reset();
			if (!OwnerStruct || !ContainerPtr) return;
			const FArrayProperty* ArrProp = CastField<FArrayProperty>(OwnerStruct->FindPropertyByName(PropName));
			if (!ArrProp) return;
			const FNameProperty* InnerNameProp = CastField<FNameProperty>(ArrProp->Inner);
			if (!InnerNameProp) return;

			FScriptArrayHelper Helper(ArrProp, ArrProp->ContainerPtrToValuePtr<void>(ContainerPtr));
			OutNames.Reserve(Helper.Num());
			for (int32 i = 0; i < Helper.Num(); ++i)
			{
				OutNames.Add(InnerNameProp->GetPropertyValue(Helper.GetRawPtr(i)));
			}
		}

		static void CollectPoseAssetsInContainer(
			const UStruct* StructType,
			const void* ContainerPtr,
			TSet<UPoseAsset*>& OutPoseAssets,
			int32 Depth = 0)
		{
			if (!StructType || !ContainerPtr || Depth > 3) return;
			for (TFieldIterator<FProperty> It(StructType, EFieldIteratorFlags::IncludeSuper); It; ++It)
			{
				const FProperty* Prop = *It;
				if (const FObjectPropertyBase* ObjP = CastField<FObjectPropertyBase>(Prop))
				{
					if (ObjP->PropertyClass && (ObjP->PropertyClass->IsChildOf(UPoseAsset::StaticClass()) || UPoseAsset::StaticClass()->IsChildOf(ObjP->PropertyClass)))
					{
						for (int32 Idx = 0; Idx < Prop->ArrayDim; ++Idx)
						{
							UObject* Val = ObjP->GetObjectPropertyValue(Prop->ContainerPtrToValuePtr<void>(ContainerPtr, Idx));
							if (UPoseAsset* PA = Cast<UPoseAsset>(Val))
							{
								OutPoseAssets.Add(PA);
							}
						}
					}
				}
				else if (const FStructProperty* StP = CastField<FStructProperty>(Prop))
				{
					for (int32 Idx = 0; Idx < Prop->ArrayDim; ++Idx)
					{
						CollectPoseAssetsInContainer(StP->Struct, Prop->ContainerPtrToValuePtr<void>(ContainerPtr, Idx), OutPoseAssets, Depth + 1);
					}
				}
			}
		}

		static void AuditAnimInstanceObjectRecursive(
			const UObject* AnimObj,
			TSet<const UObject*>& VisitedObjects,
			TSet<UPoseAsset*>& OutPoseAssets,
			FAnimPipelineOpticsReport& InOutReport)
		{
			if (!IsValid(AnimObj) || VisitedObjects.Contains(AnimObj))
			{
				return;
			}
			VisitedObjects.Add(AnimObj);

			UClass* OuterClass = AnimObj->GetClass();
			const UObject* OuterCDO = OuterClass ? OuterClass->GetDefaultObject() : nullptr;
			CollectPoseAssetsInContainer(OuterClass, AnimObj, OutPoseAssets, 0);
			if (OuterCDO && OuterCDO != AnimObj)
			{
				CollectPoseAssetsInContainer(OuterClass, OuterCDO, OutPoseAssets, 0);
			}

			UScriptStruct* AnimNodeBaseStruct = FAnimNode_Base::StaticStruct();
			UScriptStruct* CustomPropStruct = FAnimNode_CustomProperty::StaticStruct();
			UScriptStruct* LinkedGraphStruct = FAnimNode_LinkedAnimGraph::StaticStruct();
			const FObjectPropertyBase* TargetInstProp = CastField<FObjectPropertyBase>(CustomPropStruct->FindPropertyByName(TEXT("TargetInstance")));

			for (TFieldIterator<FStructProperty> It(OuterClass, EFieldIteratorFlags::IncludeSuper); It; ++It)
			{
				const FStructProperty* StructProp = *It;
				if (!StructProp || !StructProp->Struct) continue;
				if (!StructProp->Struct->IsChildOf(AnimNodeBaseStruct)) continue;

				for (int32 Idx = 0; Idx < StructProp->ArrayDim; ++Idx)
				{
					InOutReport.InspectedAnimNodeCount++;
					const void* NodePtr = StructProp->ContainerPtrToValuePtr<void>(AnimObj, Idx);
					if (!NodePtr) continue;

					if (!StructProp->Struct->IsChildOf(CustomPropStruct))
					{
						continue;
					}

					InOutReport.InspectedLinkedGraphNodeCount++;
					TArray<FName> SourceNames;
					TArray<FName> DestNames;
					ReadFNameArrayProperty(CustomPropStruct, NodePtr, TEXT("SourcePropertyNames"), SourceNames);
					ReadFNameArrayProperty(CustomPropStruct, NodePtr, TEXT("DestPropertyNames"), DestNames);

					UObject* LiveTargetInst = nullptr;
					if (TargetInstProp)
					{
						LiveTargetInst = TargetInstProp->GetObjectPropertyValue(TargetInstProp->ContainerPtrToValuePtr<void>(NodePtr));
					}

					UClass* SubClass = nullptr;
					if (StructProp->Struct->IsChildOf(LinkedGraphStruct))
					{
						const FAnimNode_LinkedAnimGraph* LinkedNode = static_cast<const FAnimNode_LinkedAnimGraph*>(NodePtr);
						SubClass = *LinkedNode->InstanceClass;
					}
					if (!SubClass && IsValid(LiveTargetInst))
					{
						SubClass = LiveTargetInst->GetClass();
					}

					if (SubClass)
					{
						// Check whether this node has runtime graph-exposed pin bindings compiled on OuterClass
						// (so wired Blueprint variables/PropertyAccess pins evaluated at runtime aren't false-flagged during static CDO audits).
						bool bNodeHasCompiledPinBindings = false;
						if (AnimObj == OuterCDO)
						{
							if (const IAnimClassInterface* OuterAnimIf = IAnimClassInterface::GetFromClass(OuterClass))
							{
								if (OuterAnimIf->GetAnimNodeProperties().Contains(StructProp))
								{
									const FExposedValueHandler& EVH = static_cast<const FAnimNode_Base*>(NodePtr)->GetEvaluateGraphExposedInputs();
									if (const FAnimNodeExposedValueHandler* RawH = EVH.GetHandler())
									{
										if (const UScriptStruct* HS = EVH.GetHandlerStruct())
										{
											if (HS->IsChildOf(FAnimNodeExposedValueHandler_Base::StaticStruct()))
											{
												const FAnimNodeExposedValueHandler_Base* BH = static_cast<const FAnimNodeExposedValueHandler_Base*>(RawH);
												if (BH->BoundFunction != NAME_None) bNodeHasCompiledPinBindings = true;
											}
											if (HS->IsChildOf(FAnimNodeExposedValueHandler_PropertyAccess::StaticStruct()))
											{
												const FAnimNodeExposedValueHandler_PropertyAccess* PAH = static_cast<const FAnimNodeExposedValueHandler_PropertyAccess*>(RawH);
												if (PAH->CopyRecords.Num() > 0) bNodeHasCompiledPinBindings = true;
											}
										}
									}
								}
							}
						}

						const UObject* SubCDO = SubClass->GetDefaultObject();
						const int32 PairCount = FMath::Min(SourceNames.Num(), DestNames.Num());
						for (int32 k = 0; k < PairCount; ++k)
						{
							if (SourceNames[k].IsNone() || DestNames[k].IsNone()) continue;
							const FProperty* SrcProp = OuterClass->FindPropertyByName(SourceNames[k]);
							const FProperty* DstProp = SubClass->FindPropertyByName(DestNames[k]);
							if (!SrcProp || !DstProp || !SubCDO) continue;

							FString SubCdoValStr;
							const bool bSubCdoNonZero = IsPropertyNonZeroOnObject(DstProp, SubCDO, SubCdoValStr);
							if (!bSubCdoNonZero) continue;

							if (IsValid(LiveTargetInst))
							{
								FString LiveDstStr;
								if (IsPropertyNonZeroOnObject(DstProp, LiveTargetInst, LiveDstStr))
								{
									continue;
								}
							}
							else if (bNodeHasCompiledPinBindings)
							{
								continue;
							}

							FString OuterLiveValStr, OuterCdoValStr;
							const bool bOuterLiveNonZero = IsPropertyNonZeroOnObject(SrcProp, AnimObj, OuterLiveValStr);
							const bool bOuterCdoNonZero = OuterCDO ? IsPropertyNonZeroOnObject(SrcProp, OuterCDO, OuterCdoValStr) : false;

							// UE 5.9 FCustomPropertyOptionalPinManager creates exposed pin storage on OuterClass initialized
							// to zero/false rather than SubCDO's non-zero default, clobbering SubInstance every frame!
							if (!bOuterLiveNonZero && !bOuterCdoNonZero)
							{
								const FString PinReport = FString::Printf(
									TEXT("%s->%s.%s (CDO=%s clobbered to %s via %s)"),
									*OuterClass->GetName(),
									*SubClass->GetName(),
									*DestNames[k].ToString(),
									*SubCdoValStr,
									*OuterLiveValStr,
									*SourceNames[k].ToString());
								InOutReport.ClobberedLinkedGraphPins.AddUnique(PinReport);
							}
						}

						if (IsValid(LiveTargetInst))
						{
							AuditAnimInstanceObjectRecursive(LiveTargetInst, VisitedObjects, OutPoseAssets, InOutReport);
						}
						else if (IsValid(SubCDO))
						{
							AuditAnimInstanceObjectRecursive(SubCDO, VisitedObjects, OutPoseAssets, InOutReport);
						}
					}
				}
			}
		}

		static int32 FindBoneCaseInsensitive(const FReferenceSkeleton& RefSkel, std::initializer_list<const TCHAR*> Candidates)
		{
			const int32 Num = RefSkel.GetNum();
			for (const TCHAR* Cand : Candidates)
			{
				const int32 Exact = RefSkel.FindBoneIndex(FName(Cand));
				if (Exact != INDEX_NONE) return Exact;
				for (int32 b = 0; b < Num; ++b)
				{
					if (RefSkel.GetBoneName(b).ToString().Equals(Cand, ESearchCase::IgnoreCase))
					{
						return b;
					}
				}
			}
			return INDEX_NONE;
		}

		static bool ComposeAnimPipelineDiagnosticStripPng(
			const FString& OutputPath,
			int32 PanelRes,
			const FReferenceSkeleton* RefSkel,
			const TArray<FTransform>& BindCS,
			const TArray<FTransform>& LiveCS,
			const TSet<int32>& FlaggedBoneIndices,
			const FVector& LeftAxisCS,
			const FVector& FwdAxisCS,
			const FVector& UpAxisCS,
			const FAnimPipelineOpticsReport& Report)
		{
			const int32 HeaderH = 34;
			const int32 FooterH = 38;
			const int32 CanvasW = PanelRes * 4;
			const int32 CanvasH = HeaderH + PanelRes + FooterH;
			TArray<FColor> Canvas;
			Canvas.Init(FColor(18, 20, 26, 255), CanvasW * CanvasH);

			for (int32 y = 0; y < HeaderH; ++y)
			{
				for (int32 x = 0; x < CanvasW; ++x)
				{
					Canvas[y * CanvasW + x] = FColor(28, 31, 38, 255);
				}
			}
			const int32 HdrScale = (PanelRes >= 335) ? 2 : 1;
			const int32 HdrY = (HdrScale == 2) ? 10 : 13;
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("1: FRONT BIND vs LIVE RIG"), 10, HdrY, FColor(220, 228, 240, 255), HdrScale);
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("2: SIDE RIG & TWIST CHAINS"), PanelRes + 10, HdrY, FColor(220, 228, 240, 255), HdrScale);
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("3: LINKED GRAPH PIN AUDIT"), PanelRes * 2 + 10, HdrY, FColor(255, 215, 130, 255), HdrScale);
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("4: RETARGET, ROM & GIRDLE"), PanelRes * 3 + 10, HdrY, FColor(160, 235, 205, 255), HdrScale);

			auto ShouldSkipVirtualIkStickBone = [&](int32 BoneIdx) -> bool
			{
				if (!RefSkel || BoneIdx <= 0 || BoneIdx >= RefSkel->GetNum()) return false;
				const FString Low = RefSkel->GetBoneName(BoneIdx).ToString().ToLower();
				return Low.StartsWith(TEXT("ik_")) || Low.StartsWith(TEXT("vb ")) || Low.StartsWith(TEXT("vb_")) || Low.StartsWith(TEXT("virtual_"));
			};

			// Panels 1 & 2: Orthographic Bind (muted slate) vs Live (cyan / crimson highlighted) Skeleton Projection
			if (RefSkel && BindCS.Num() == RefSkel->GetNum() && BindCS.Num() > 1)
			{
				double MinH = 1e18, MaxH = -1e18, MinX = 1e18, MaxX = -1e18, MinY = 1e18, MaxY = -1e18;
				const TArray<FTransform>& BoundsPose = (LiveCS.Num() == BindCS.Num()) ? LiveCS : BindCS;
				for (int32 b = 0; b < BoundsPose.Num(); ++b)
				{
					if (ShouldSkipVirtualIkStickBone(b)) continue;
					const FVector P = BoundsPose[b].GetLocation();
					const double LX = FVector::DotProduct(P, LeftAxisCS);
					const double LY = FVector::DotProduct(P, FwdAxisCS);
					const double LZ = FVector::DotProduct(P, UpAxisCS);
					MinX = FMath::Min(MinX, LX); MaxX = FMath::Max(MaxX, LX);
					MinY = FMath::Min(MinY, LY); MaxY = FMath::Max(MaxY, LY);
					MinH = FMath::Min(MinH, LZ); MaxH = FMath::Max(MaxH, LZ);
				}
				for (int32 b = 0; b < BindCS.Num(); ++b)
				{
					if (ShouldSkipVirtualIkStickBone(b)) continue;
					const FVector P = BindCS[b].GetLocation();
					MinH = FMath::Min(MinH, FVector::DotProduct(P, UpAxisCS));
					MaxH = FMath::Max(MaxH, FVector::DotProduct(P, UpAxisCS));
				}

				const double Span = FMath::Max3(MaxH - MinH, MaxX - MinX, MaxY - MinY) * 1.14;
				const double SafeSpan = FMath::Max(Span, 20.0);
				const double MidX = 0.5 * (MinX + MaxX);
				const double MidY = 0.5 * (MinY + MaxY);
				const double MidZ = 0.5 * (MinH + MaxH);

				auto DrawSkeletonPanel = [&](int32 PanelOffsetX, const FVector& HorizAxis)
				{
					const double MidHoriz = (HorizAxis.Equals(LeftAxisCS, 1e-3)) ? MidX : MidY;
					auto MapPt = [&](const FVector& PosCS) -> FIntPoint
					{
						const double H = (FVector::DotProduct(PosCS, HorizAxis) - MidHoriz) / SafeSpan;
						const double V = (FVector::DotProduct(PosCS, UpAxisCS) - MidZ) / SafeSpan;
						const int32 PX = PanelOffsetX + FMath::Clamp(FMath::RoundToInt((0.5 + H) * PanelRes), 6, PanelRes - 7);
						const int32 PY = HeaderH + FMath::Clamp(FMath::RoundToInt((0.5 - V) * PanelRes), 6, PanelRes - 7);
						return FIntPoint(PX, PY);
					};

					// Draw bind pose in dark steel blue
					for (int32 b = 1; b < RefSkel->GetNum(); ++b)
					{
						if (ShouldSkipVirtualIkStickBone(b)) continue;
						const int32 PIdx = RefSkel->GetParentIndex(b);
						if (PIdx < 0 || PIdx >= RefSkel->GetNum() || ShouldSkipVirtualIkStickBone(PIdx)) continue;
						const FIntPoint A = MapPt(BindCS[PIdx].GetLocation());
						const FIntPoint B = MapPt(BindCS[b].GetLocation());
						DrawLineSegment(Canvas, CanvasW, CanvasH, A.X, A.Y, B.X, B.Y, FColor(62, 74, 96, 255), 1);
					}

					// Draw live pose in cyan, highlighting offending clavicle/twist/starved bones in bright crimson
					if (LiveCS.Num() == BindCS.Num())
					{
						for (int32 b = 1; b < RefSkel->GetNum(); ++b)
						{
							if (ShouldSkipVirtualIkStickBone(b)) continue;
							const int32 PIdx = RefSkel->GetParentIndex(b);
							if (PIdx < 0 || PIdx >= RefSkel->GetNum() || ShouldSkipVirtualIkStickBone(PIdx)) continue;
							const FIntPoint A = MapPt(LiveCS[PIdx].GetLocation());
							const FIntPoint B = MapPt(LiveCS[b].GetLocation());
							const bool bFlagged = FlaggedBoneIndices.Contains(b) || FlaggedBoneIndices.Contains(PIdx);
							const FColor Col = bFlagged ? FColor(255, 75, 85, 255) : FColor(90, 225, 245, 255);
							DrawLineSegment(Canvas, CanvasW, CanvasH, A.X, A.Y, B.X, B.Y, Col, bFlagged ? 2 : 1);
						}
					}
				};

				DrawSkeletonPanel(0, LeftAxisCS);
				DrawSkeletonPanel(PanelRes, FwdAxisCS);
			}

			// Panel 3: Linked AnimGraph & Pin-Clobber Telemetry
			const int32 P3X = PanelRes * 2 + 12;
			int32 Y3 = HeaderH + 14;
			DrawBitmapText(Canvas, CanvasW, CanvasH,
				FString::Printf(TEXT("MAIN ABP: %s"), Report.MainAnimClassName.IsEmpty() ? TEXT("(none)") : *Report.MainAnimClassName.Left(28)),
				P3X, Y3, FColor(215, 225, 240, 255), 1);
			Y3 += 14;
			DrawBitmapText(Canvas, CanvasW, CanvasH,
				FString::Printf(TEXT("POSTPROC: %s (%s)"),
					Report.PostProcessAnimClassName.IsEmpty() ? TEXT("(none)") : *Report.PostProcessAnimClassName.Left(22),
					Report.bPostProcessInstanceActive ? TEXT("ACTIVE") : TEXT("OFF/ASSET")),
				P3X, Y3, Report.bPostProcessSkeletonMismatch ? FColor(255, 95, 95, 255) : FColor(180, 230, 200, 255), 1);
			Y3 += 14;
			DrawBitmapText(Canvas, CanvasW, CanvasH,
				FString::Printf(TEXT("ANIM NODES: %d  LINKED NODES: %d"), Report.InspectedAnimNodeCount, Report.InspectedLinkedGraphNodeCount),
				P3X, Y3, FColor(200, 210, 225, 255), 1);
			Y3 += 18;
			DrawBitmapText(Canvas, CanvasW, CanvasH,
				FString::Printf(TEXT("ZERO-CLOBBERED CDO PINS: %d"), Report.ClobberedLinkedGraphPinCount),
				P3X, Y3, (Report.ClobberedLinkedGraphPinCount > 0) ? FColor(255, 95, 95, 255) : FColor(110, 235, 155, 255), 1);
			Y3 += 14;
			for (int32 i = 0; i < FMath::Min(8, Report.ClobberedLinkedGraphPins.Num()); ++i)
			{
				if (Y3 + 12 > HeaderH + PanelRes - 8) break;
				DrawBitmapText(Canvas, CanvasW, CanvasH, Report.ClobberedLinkedGraphPins[i].Left(44), P3X, Y3, FColor(255, 165, 125, 255), 1);
				Y3 += 12;
			}

			// Panel 4: Retarget Starvation, PoseAsset ROM & Girdle Plunge
			const int32 P4X = PanelRes * 3 + 12;
			int32 Y4 = HeaderH + 14;
			DrawBitmapText(Canvas, CanvasW, CanvasH,
				FString::Printf(TEXT("STATUS: %s"), Report.bPassed ? TEXT("PASS") : *Report.FailureCode),
				P4X, Y4, Report.bPassed ? FColor(95, 235, 145, 255) : FColor(255, 95, 95, 255), 1);
			Y4 += 16;
			DrawBitmapText(Canvas, CanvasW, CanvasH,
				FString::Printf(TEXT("POSE ASSETS: %d  POSES: %d (ROM=%d)"),
					Report.DiscoveredPoseAssetCount, Report.TotalCorrectivePoseCount, Report.ActiveCorrectivePoseCountInRom),
				P4X, Y4, FColor(215, 225, 240, 255), 1);
			Y4 += 14;
			DrawBitmapText(Canvas, CanvasW, CanvasH,
				FString::Printf(TEXT("STARVED SKELETON-MODE BONES: %d"), Report.StarvedSkeletonRetargetBoneCount),
				P4X, Y4, (Report.StarvedSkeletonRetargetBoneCount > 0) ? FColor(255, 110, 110, 255) : FColor(130, 230, 170, 255), 1);
			Y4 += 14;
			for (int32 i = 0; i < FMath::Min(4, Report.StarvedSkeletonRetargetBoneNames.Num()); ++i)
			{
				DrawBitmapText(Canvas, CanvasW, CanvasH, FString::Printf(TEXT(" - %s"), *Report.StarvedSkeletonRetargetBoneNames[i].Left(38)),
					P4X, Y4, FColor(255, 175, 130, 255), 1);
				Y4 += 12;
			}
			Y4 += 6;
			DrawBitmapText(Canvas, CanvasW, CanvasH,
				FString::Printf(TEXT("MAX TWIST JUMP: %.1f deg (%s)"),
					Report.MaxTwistBoneCounterRotDeg,
					Report.WorstTwistBonePair.IsEmpty() ? TEXT("ok") : *Report.WorstTwistBonePair.Left(18)),
				P4X, Y4, FColor(215, 225, 240, 255), 1);
			Y4 += 14;
			DrawBitmapText(Canvas, CanvasW, CanvasH,
				FString::Printf(TEXT("GIRDLE PLUNGE: %.1f mm (%.1f%% torso)"),
					Report.ShoulderGirdleVerticalPlungeMm, Report.ShoulderGirdlePlungeTorsoRatio * 100.0f),
				P4X, Y4, FColor(255, 215, 130, 255), 1);
			Y4 += 14;
			DrawBitmapText(Canvas, CanvasW, CanvasH,
				FString::Printf(TEXT("NECK LEN RATIO: %.3fx  PEC SKEW: %.1f mm"),
					Report.NeckSegmentLengthRatio, Report.BilateralPecAsymmetryMm),
				P4X, Y4, FColor(185, 220, 250, 255), 1);

			for (int32 p = 1; p < 4; ++p)
			{
				DrawLineSegment(Canvas, CanvasW, CanvasH, PanelRes * p, 0, PanelRes * p, HeaderH + PanelRes, FColor(55, 62, 75, 255), 2);
			}

			const FString Footer = FString::Printf(
				TEXT("ADO ANIM PIPELINE | %s | ClobberedPins=%d StarvedRetarget=%d Twist=%.1fdeg Plunge=%.1fmm(%.1f%%) Neck=%.2fx | %s"),
				*Report.TargetName,
				Report.ClobberedLinkedGraphPinCount,
				Report.StarvedSkeletonRetargetBoneCount,
				Report.MaxTwistBoneCounterRotDeg,
				Report.ShoulderGirdleVerticalPlungeMm,
				Report.ShoulderGirdlePlungeTorsoRatio * 100.0f,
				Report.NeckSegmentLengthRatio,
				Report.bPassed ? TEXT("PASS") : *Report.FailureCode);
			const int32 FooterScale = (Footer.Len() * 12 + 28 <= CanvasW) ? 2 : 1;
			DrawBitmapText(Canvas, CanvasW, CanvasH, Footer, 12, HeaderH + PanelRes + 11,
				Report.bPassed ? FColor(135, 240, 170, 255) : FColor(255, 125, 125, 255), FooterScale);

			return SaveColorBufferToPng(OutputPath, CanvasW, CanvasH, Canvas);
		}
	}

	FAnimPipelineOpticsReport AuditAnimBlueprintAndCorrectivePipelineOptics(
		UObject* TargetActorMeshOrComponent,
		const FAnimPipelineOpticsConfig& Config)
	{
		using namespace AnimPipelineOpticsInternal;

		FAnimPipelineOpticsReport Report;
		if (!IsValid(TargetActorMeshOrComponent) ||
			TargetActorMeshOrComponent->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject))
		{
			Report.FailureCode = TEXT("ANIM_PIPELINE_INVALID_TARGET");
			Report.FailureCodes.Add(Report.FailureCode);
			Report.SummaryLog = TEXT("[ADO AnimPipelineOptics] Invalid or null target.");
			return Report;
		}

		Report.TargetName = TargetActorMeshOrComponent->GetName();

		TArray<USkeletalMeshComponent*> AuditedComps;
		USkeletalMeshComponent* PrimaryComp = nullptr;
		USkeletalMesh* PrimaryMesh = nullptr;

		UAnimInstance* ExplicitAnimInst = nullptr;
		if (AActor* Act = Cast<AActor>(TargetActorMeshOrComponent))
		{
			TArray<UPrimitiveComponent*> Prims;
			CollectActorHierarchyPrimitiveComponents(Act, Prims, true);
			int32 BestPrimaryScore = INT_MIN;
			for (UPrimitiveComponent* P : Prims)
			{
				USkeletalMeshComponent* Sk = Cast<USkeletalMeshComponent>(P);
				if (!IsValid(Sk) || !Sk->GetSkeletalMeshAsset()) continue;
				AuditedComps.Add(Sk);
				const FString Low = Sk->GetName().ToLower();
				const bool bIsHeadOrHair = Low.Contains(TEXT("face")) || Low.Contains(TEXT("head")) || Low.Contains(TEXT("hair")) || Low.Contains(TEXT("beard"));
				const int32 Score = (Sk->IsVisible() ? 10000 : 0) +
					(!bIsHeadOrHair ? 5000 : 0) +
					(!Sk->LeaderPoseComponent.IsValid() ? 2000 : 0) +
					(ClassifyComponentLayerRank(Sk) == 0 ? 1000 : 0) +
					FMath::Min(Sk->GetSkeletalMeshAsset()->GetRefSkeleton().GetNum(), 900);
				if (Score > BestPrimaryScore)
				{
					BestPrimaryScore = Score;
					PrimaryComp = Sk;
				}
			}
			if (PrimaryComp) PrimaryMesh = PrimaryComp->GetSkeletalMeshAsset();
		}
		else if (USkeletalMeshComponent* SkComp = Cast<USkeletalMeshComponent>(TargetActorMeshOrComponent))
		{
			PrimaryComp = SkComp;
			PrimaryMesh = SkComp->GetSkeletalMeshAsset();
			if (PrimaryMesh) AuditedComps.Add(SkComp);
		}
		else if (USkeletalMesh* SkMesh = Cast<USkeletalMesh>(TargetActorMeshOrComponent))
		{
			PrimaryMesh = SkMesh;
		}
		else if (UAnimInstance* DirectAnimInst = Cast<UAnimInstance>(TargetActorMeshOrComponent))
		{
			ExplicitAnimInst = DirectAnimInst;
			// Note: UE 5.9 UAnimInstance::GetSkelMeshComponent() calls CastChecked<USkeletalMeshComponent>(GetOuter()),
			// which fatally asserts on unattached UAnimInstance objects; always use safe Cast<USkeletalMeshComponent>(GetOuter()).
			PrimaryComp = Cast<USkeletalMeshComponent>(DirectAnimInst->GetOuter());
			PrimaryMesh = PrimaryComp ? PrimaryComp->GetSkeletalMeshAsset() : nullptr;
			if (PrimaryComp && PrimaryMesh)
			{
				AuditedComps.Add(PrimaryComp);
			}
			else
			{
				// Unattached UAnimInstance with no live USkeletalMeshComponent: still audit linked-graph CDO pin clobbering AND USkeleton retarget starvation!
				TSet<const UObject*> Visited;
				TSet<UPoseAsset*> PoseAssets;
				if (IsValid(Config.OptionalPoseAsset)) PoseAssets.Add(Config.OptionalPoseAsset);
				Report.bHasMainAnimInstance = true;
				Report.MainAnimClassName = DirectAnimInst->GetClass()->GetName();
				AuditAnimInstanceObjectRecursive(DirectAnimInst, Visited, PoseAssets, Report);
				Report.ClobberedLinkedGraphPinCount = Report.ClobberedLinkedGraphPins.Num();
				Report.DiscoveredPoseAssetCount = PoseAssets.Num();

				USkeleton* FallbackSkel = DirectAnimInst->CurrentSkeleton;
				if (!FallbackSkel)
				{
					if (IAnimClassInterface* AnimIf = IAnimClassInterface::GetFromClass(DirectAnimInst->GetClass()))
					{
						FallbackSkel = AnimIf->GetTargetSkeleton();
					}
				}
				TSet<FName> UnattachedTranslatingBones;
				for (UPoseAsset* PA : PoseAssets)
				{
					if (!IsValid(PA)) continue;
					const int32 NumPoses = PA->GetNumPoses();
					Report.TotalCorrectivePoseCount += NumPoses;
#if WITH_EDITOR
					USkeleton* PaSkel = PA->GetSkeleton() ? PA->GetSkeleton() : FallbackSkel;
					if (PaSkel)
					{
						const FReferenceSkeleton& PaRef = PaSkel->GetReferenceSkeleton();
						const TArray<FTransform>& RefPoses = PaRef.GetRefBonePose();
						const TArray<FName>& TrackNames = PA->GetTrackNames();
						for (int32 p = 0; p < NumPoses; ++p)
						{
							TArray<FTransform> FullPose;
							if (!PA->GetFullPose(p, FullPose)) continue;
							const int32 Cnt = FMath::Min(TrackNames.Num(), FullPose.Num());
							for (int32 t = 0; t < Cnt; ++t)
							{
								const int32 RefIdx = PaRef.FindBoneIndex(TrackNames[t]);
								if (RefIdx != INDEX_NONE && RefPoses.IsValidIndex(RefIdx) &&
									FVector::DistSquared(FullPose[t].GetLocation(), RefPoses[RefIdx].GetLocation()) > 0.05 * 0.05)
								{
									UnattachedTranslatingBones.Add(TrackNames[t]);
								}
							}
						}
					}
#endif
				}
				if (FallbackSkel)
				{
					const FReferenceSkeleton& SkelRef = FallbackSkel->GetReferenceSkeleton();
					for (int32 b = 0; b < SkelRef.GetNum(); ++b)
					{
						const FName BName = SkelRef.GetBoneName(b);
						const FString LowB = BName.ToString().ToLower();
						const bool bPoseTrans = UnattachedTranslatingBones.Contains(BName);
						const bool bExplicitTrans = LowB.StartsWith(TEXT("pp_")) || LowB.Contains(TEXT("pec"));
						if (!bPoseTrans && !bExplicitTrans) continue;
						if (FallbackSkel->GetBoneTranslationRetargetingMode(b) == EBoneTranslationRetargetingMode::Skeleton)
						{
							Report.StarvedSkeletonRetargetBoneNames.AddUnique(BName.ToString());
						}
					}
				}
				Report.StarvedSkeletonRetargetBoneCount = Report.StarvedSkeletonRetargetBoneNames.Num();

				if (Report.ClobberedLinkedGraphPinCount > 0)
				{
					Report.FailureCodes.AddUnique(TEXT("ANIM_LINKED_GRAPH_CDO_ZERO_PIN_CLOBBER"));
					Report.FailureCode = TEXT("ANIM_LINKED_GRAPH_CDO_ZERO_PIN_CLOBBER");
				}
				if (Report.StarvedSkeletonRetargetBoneCount > 0)
				{
					Report.FailureCodes.AddUnique(TEXT("ANIM_SKELETON_RETARGET_STARVES_CORRECTIVE_TRANSLATION"));
					if (Report.FailureCode == TEXT("NONE")) Report.FailureCode = TEXT("ANIM_SKELETON_RETARGET_STARVES_CORRECTIVE_TRANSLATION");
				}
				Report.bPassed = (Report.FailureCodes.Num() == 0);
				if (!Config.OptionalDiagnosticStripPngPath.IsEmpty())
				{
					const int32 SafeRes = FMath::Clamp(Config.StripResolution, 192, 1024);
					TArray<FTransform> EmptyBindCS;
					const FReferenceSkeleton* SkelRefPtr = FallbackSkel ? &FallbackSkel->GetReferenceSkeleton() : nullptr;
					if (SkelRefPtr) ComputeRefPoseComponentSpace(*SkelRefPtr, EmptyBindCS);
					TSet<int32> EmptyFlags;
					if (ComposeAnimPipelineDiagnosticStripPng(
						Config.OptionalDiagnosticStripPngPath,
						SafeRes,
						SkelRefPtr,
						EmptyBindCS,
						EmptyBindCS,
						EmptyFlags,
						FVector(1, 0, 0),
						FVector(0, 1, 0),
						FVector(0, 0, 1),
						Report))
					{
						Report.DiagnosticStripPngPath = Config.OptionalDiagnosticStripPngPath;
					}
				}
				Report.SummaryLog = FString::Printf(
					TEXT("[ADO AnimPipelineOptics] Unattached AnimInstance %s: %s (ClobberedPins=%d StarvedRetarget=%d)"),
					*Report.MainAnimClassName, Report.bPassed ? TEXT("PASS") : *Report.FailureCode,
					Report.ClobberedLinkedGraphPinCount, Report.StarvedSkeletonRetargetBoneCount);
				return Report;
			}
		}

		if (!PrimaryMesh)
		{
			Report.FailureCode = TEXT("ANIM_PIPELINE_INVALID_TARGET");
			Report.FailureCodes.Add(Report.FailureCode);
			Report.SummaryLog = FString::Printf(TEXT("[ADO AnimPipelineOptics] Target '%s' has no valid USkeletalMesh."), *Report.TargetName);
			return Report;
		}

		TSet<const UObject*> VisitedAnimObjects;
		TSet<UPoseAsset*> DiscoveredPoseAssets;
		if (IsValid(Config.OptionalPoseAsset))
		{
			DiscoveredPoseAssets.Add(Config.OptionalPoseAsset);
		}

		auto AuditMeshAndCompGraphs = [&](USkeletalMesh* Mesh, USkeletalMeshComponent* Comp)
		{
			if (!IsValid(Mesh)) return;
			USkeleton* MeshSkeleton = Mesh->GetSkeleton();

			TSubclassOf<UAnimInstance> PostProcClass = Mesh->GetPostProcessAnimBlueprint();
			if (*PostProcClass != nullptr)
			{
				Report.bHasPostProcessAnimBlueprint = true;
				if (Report.PostProcessAnimClassName.IsEmpty())
				{
					Report.PostProcessAnimClassName = PostProcClass->GetName();
				}
				if (IAnimClassInterface* AnimIf = IAnimClassInterface::GetFromClass(*PostProcClass))
				{
					USkeleton* TargetSkel = AnimIf->GetTargetSkeleton();
					if (TargetSkel && MeshSkeleton && TargetSkel != MeshSkeleton)
					{
						Report.bPostProcessSkeletonMismatch = true;
					}
				}
			}

			if (Comp)
			{
				UAnimInstance* MainInst = Comp->GetAnimInstance();
				if (!MainInst && Comp == PrimaryComp && IsValid(ExplicitAnimInst) && ExplicitAnimInst != Comp->PostProcessAnimInstance)
				{
					MainInst = ExplicitAnimInst;
				}
				if (MainInst)
				{
					Report.bHasMainAnimInstance = true;
					if (Report.MainAnimClassName.IsEmpty())
					{
						Report.MainAnimClassName = MainInst->GetClass()->GetName();
					}
					AuditAnimInstanceObjectRecursive(MainInst, VisitedAnimObjects, DiscoveredPoseAssets, Report);
				}
				else if (*Comp->AnimClass != nullptr)
				{
					if (Report.MainAnimClassName.IsEmpty())
					{
						Report.MainAnimClassName = Comp->AnimClass->GetName();
					}
					AuditAnimInstanceObjectRecursive(Comp->AnimClass->GetDefaultObject(), VisitedAnimObjects, DiscoveredPoseAssets, Report);
				}

				if (UAnimInstance* PPInst = Comp->PostProcessAnimInstance)
				{
					if (!Comp->GetDisablePostProcessBlueprint())
					{
						Report.bPostProcessInstanceActive = true;
					}
					Report.bHasPostProcessAnimBlueprint = true;
					if (Report.PostProcessAnimClassName.IsEmpty())
					{
						Report.PostProcessAnimClassName = PPInst->GetClass()->GetName();
					}
					if (IAnimClassInterface* AnimIf = IAnimClassInterface::GetFromClass(PPInst->GetClass()))
					{
						USkeleton* TargetSkel = AnimIf->GetTargetSkeleton();
						if (TargetSkel && MeshSkeleton && TargetSkel != MeshSkeleton)
						{
							Report.bPostProcessSkeletonMismatch = true;
						}
					}
					AuditAnimInstanceObjectRecursive(PPInst, VisitedAnimObjects, DiscoveredPoseAssets, Report);
				}
				else if (*PostProcClass != nullptr)
				{
					AuditAnimInstanceObjectRecursive(PostProcClass->GetDefaultObject(), VisitedAnimObjects, DiscoveredPoseAssets, Report);
				}
			}
			else if (*PostProcClass != nullptr)
			{
				AuditAnimInstanceObjectRecursive(PostProcClass->GetDefaultObject(), VisitedAnimObjects, DiscoveredPoseAssets, Report);
			}
		};

		if (AuditedComps.Num() > 0)
		{
			for (USkeletalMeshComponent* C : AuditedComps)
			{
				AuditMeshAndCompGraphs(C->GetSkeletalMeshAsset(), C);
			}
		}
		else
		{
			AuditMeshAndCompGraphs(PrimaryMesh, nullptr);
		}
		if (IsValid(ExplicitAnimInst))
		{
			const UAnimInstance* PrimaryPP = PrimaryComp ? PrimaryComp->PostProcessAnimInstance.Get() : nullptr;
			if (ExplicitAnimInst != PrimaryPP)
			{
				Report.bHasMainAnimInstance = true;
				if (Report.MainAnimClassName.IsEmpty())
				{
					Report.MainAnimClassName = ExplicitAnimInst->GetClass()->GetName();
				}
			}
			AuditAnimInstanceObjectRecursive(ExplicitAnimInst, VisitedAnimObjects, DiscoveredPoseAssets, Report);
		}

		Report.ClobberedLinkedGraphPinCount = Report.ClobberedLinkedGraphPins.Num();
		Report.DiscoveredPoseAssetCount = DiscoveredPoseAssets.Num();

		// Collect bones that carry corrective translation in discovered PoseAssets
		TSet<FName> PoseAssetTranslatingBones;
		for (UPoseAsset* PA : DiscoveredPoseAssets)
		{
			if (!IsValid(PA)) continue;
			const int32 NumPoses = PA->GetNumPoses();
			Report.TotalCorrectivePoseCount += NumPoses;
#if WITH_EDITOR
			const TArray<FName>& TrackNames = PA->GetTrackNames();
			USkeleton* PaSkel = PA->GetSkeleton();
			const FReferenceSkeleton* PaRef = PaSkel ? &PaSkel->GetReferenceSkeleton() : &PrimaryMesh->GetRefSkeleton();
			const TArray<FTransform>& RefPoses = PaRef->GetRefBonePose();

			for (int32 p = 0; p < NumPoses; ++p)
			{
				TArray<FTransform> FullPose;
				if (!PA->GetFullPose(p, FullPose)) continue;
				const int32 Count = FMath::Min(TrackNames.Num(), FullPose.Num());
				for (int32 t = 0; t < Count; ++t)
				{
					const int32 RefIdx = PaRef->FindBoneIndex(TrackNames[t]);
					if (RefIdx != INDEX_NONE && RefPoses.IsValidIndex(RefIdx))
					{
						if (FVector::DistSquared(FullPose[t].GetLocation(), RefPoses[RefIdx].GetLocation()) > 0.05 * 0.05)
						{
							PoseAssetTranslatingBones.Add(TrackNames[t]);
						}
					}
				}
			}
#endif
		}

		// Audit USkeleton EBoneTranslationRetargetingMode::Skeleton corrective translation starvation
		const FReferenceSkeleton& RefSkel = PrimaryMesh->GetRefSkeleton();
		TSet<int32> FlaggedMeshBoneIndices;
		if (USkeleton* Skel = PrimaryMesh->GetSkeleton())
		{
			const FReferenceSkeleton& SkelRef = Skel->GetReferenceSkeleton();
			for (int32 SkelBoneIdx = 0; SkelBoneIdx < SkelRef.GetNum(); ++SkelBoneIdx)
			{
				const FName BName = SkelRef.GetBoneName(SkelBoneIdx);
				const FString LowB = BName.ToString().ToLower();
				const bool bIsPoseTranslating = PoseAssetTranslatingBones.Contains(BName);
				const bool bIsExplicitTranslatingHelper = LowB.StartsWith(TEXT("pp_")) || LowB.Contains(TEXT("pec"));
				const bool bIsHelperCorrective = IsCorrectiveHelperBoneName(BName.ToString());
				if (!bIsPoseTranslating && !bIsHelperCorrective) continue;

				// When PoseAsset track data is available, only flag bones that actually carry translation tracks (or explicit pp_*/pec bones),
				// avoiding false positives on pure-rotation MetaHuman *_Half elbow/knee/wrist helpers.
				if (PoseAssetTranslatingBones.Num() > 0)
				{
					if (!bIsPoseTranslating && !bIsExplicitTranslatingHelper) continue;
				}
				else if (!bIsExplicitTranslatingHelper)
				{
					continue;
				}

				const EBoneTranslationRetargetingMode::Type Mode = Skel->GetBoneTranslationRetargetingMode(SkelBoneIdx);
				if (Mode == EBoneTranslationRetargetingMode::Skeleton)
				{
					Report.StarvedSkeletonRetargetBoneNames.AddUnique(BName.ToString());
					const int32 MeshBIdx = RefSkel.FindBoneIndex(BName);
					if (MeshBIdx != INDEX_NONE) FlaggedMeshBoneIndices.Add(MeshBIdx);
				}
			}
		}
		Report.StarvedSkeletonRetargetBoneCount = Report.StarvedSkeletonRetargetBoneNames.Num();

		// Compute Bind Component-Space Pose and Intrinsic Torso Coordinate Axes
		TArray<FTransform> BindCS;
		ComputeRefPoseComponentSpace(RefSkel, BindCS);

		const int32 PelvisIdx = FindBoneCaseInsensitive(RefSkel, { TEXT("pelvis"), TEXT("hips"), TEXT("mixamorig:Hips"), TEXT("root") });
		const int32 NeckIdx = FindBoneCaseInsensitive(RefSkel, { TEXT("neck_01"), TEXT("neck"), TEXT("mixamorig:Neck"), TEXT("spine_05") });
		const int32 HeadIdx = FindBoneCaseInsensitive(RefSkel, { TEXT("head"), TEXT("mixamorig:Head") });
		const int32 ClavLIdx = FindBoneCaseInsensitive(RefSkel, { TEXT("clavicle_l"), TEXT("mixamorig:LeftShoulder"), TEXT("shoulder.L") });
		const int32 ClavRIdx = FindBoneCaseInsensitive(RefSkel, { TEXT("clavicle_r"), TEXT("mixamorig:RightShoulder"), TEXT("shoulder.R") });
		const int32 UpArmLIdx = FindBoneCaseInsensitive(RefSkel, { TEXT("upperarm_l"), TEXT("mixamorig:LeftArm"), TEXT("upper_arm.L") });
		const int32 UpArmRIdx = FindBoneCaseInsensitive(RefSkel, { TEXT("upperarm_r"), TEXT("mixamorig:RightArm"), TEXT("upper_arm.R") });
		const int32 ThighLIdx = FindBoneCaseInsensitive(RefSkel, { TEXT("thigh_l"), TEXT("mixamorig:LeftUpLeg"), TEXT("thigh.L") });

		FVector BindUpCS(0, 0, 1);
		FVector BindLeftCS(1, 0, 0);
		FVector BindFwdCS(0, 1, 0);
		double BindTorsoLenCm = 45.0;
		if (PelvisIdx != INDEX_NONE && NeckIdx != INDEX_NONE)
		{
			const FVector SpineVec = BindCS[NeckIdx].GetLocation() - BindCS[PelvisIdx].GetLocation();
			if (SpineVec.Size() > 5.0)
			{
				BindTorsoLenCm = SpineVec.Size();
				BindUpCS = SpineVec.GetSafeNormal();
			}
		}
		if (UpArmLIdx != INDEX_NONE && UpArmRIdx != INDEX_NONE)
		{
			const FVector RawL = BindCS[UpArmLIdx].GetLocation() - BindCS[UpArmRIdx].GetLocation();
			const FVector OrthoL = (RawL - BindUpCS * FVector::DotProduct(RawL, BindUpCS)).GetSafeNormal();
			if (!OrthoL.IsNearlyZero())
			{
				BindLeftCS = OrthoL;
				BindFwdCS = FVector::CrossProduct(BindUpCS, BindLeftCS).GetSafeNormal();
			}
		}

		// Live Component-Space Pose checks: Twist-Bone Counter-Rotation, Shoulder-Girdle Plunge, Pec Skew & ROM Liveness
		TArray<FTransform> LiveCS;
		if (PrimaryComp)
		{
			const USkinnedMeshComponent* PoseLeader = PrimaryComp->LeaderPoseComponent.IsValid()
				? PrimaryComp->LeaderPoseComponent.Get()
				: PrimaryComp;
			const TArray<FTransform>& RawCS = PoseLeader->GetComponentSpaceTransforms();
			if (RawCS.Num() == RefSkel.GetNum())
			{
				LiveCS = RawCS;
			}
			else if (RawCS.Num() > 0 && PoseLeader != PrimaryComp && PoseLeader->GetSkinnedAsset())
			{
				// Map leader CS transforms to PrimaryMesh bone indices by bone name
				const FReferenceSkeleton& LeaderRef = PoseLeader->GetSkinnedAsset()->GetRefSkeleton();
				LiveCS = BindCS;
				for (int32 b = 0; b < RefSkel.GetNum(); ++b)
				{
					const int32 LIdx = LeaderRef.FindBoneIndex(RefSkel.GetBoneName(b));
					if (LIdx != INDEX_NONE && RawCS.IsValidIndex(LIdx))
					{
						LiveCS[b] = RawCS[LIdx];
					}
				}
			}
		}

		// 3. Synthetic 110-deg Arm + 85-deg Thigh ROM Corrective Liveness Check (non-destructive, restored on exit)
		bool bRanSyntheticRomEvaluation = false;
		if (LiveCS.Num() == RefSkel.GetNum())
		{
			// 1. Limb Twist-Bone Axial Counter-Rotation Jump
			for (int32 b = 1; b < RefSkel.GetNum(); ++b)
			{
				const FString BStr = RefSkel.GetBoneName(b).ToString();
				const FString Low = BStr.ToLower();
				if (!Low.Contains(TEXT("twist"))) continue;

				const int32 ParentIdx = RefSkel.GetParentIndex(b);
				if (ParentIdx < 0 || ParentIdx >= RefSkel.GetNum()) continue;

				// Compare live local rotation relative to bind local rotation
				const FQuat BindLocalQ = (BindCS[ParentIdx].GetRotation().Inverse() * BindCS[b].GetRotation()).GetNormalized();
				const FQuat LiveLocalQ = (LiveCS[ParentIdx].GetRotation().Inverse() * LiveCS[b].GetRotation()).GetNormalized();
				const FQuat DeltaQ = (BindLocalQ.Inverse() * LiveLocalQ).GetNormalized();

				// Determine bone's longitudinal axis in parent space (toward twist bone or child segment)
				FVector LimbAxis = BindCS[ParentIdx].GetRotation().UnrotateVector(BindCS[b].GetLocation() - BindCS[ParentIdx].GetLocation());
				if (LimbAxis.SizeSquared() < 1.0)
				{
					// Twist bone co-located with parent origin (e.g. upperarm_twist_01_l at upperarm_l): find distal limb child!
					for (int32 c = ParentIdx + 1; c < RefSkel.GetNum(); ++c)
					{
						if (RefSkel.GetParentIndex(c) == ParentIdx && !RefSkel.GetBoneName(c).ToString().ToLower().Contains(TEXT("twist")))
						{
							const FVector ToChild = BindCS[ParentIdx].GetRotation().UnrotateVector(BindCS[c].GetLocation() - BindCS[ParentIdx].GetLocation());
							if (ToChild.SizeSquared() > LimbAxis.SizeSquared())
							{
								LimbAxis = ToChild;
							}
						}
					}
				}
				LimbAxis = LimbAxis.GetSafeNormal();
				if (LimbAxis.IsNearlyZero()) LimbAxis = FVector(1, 0, 0);

				FQuat SwingQ, TwistQ;
				DeltaQ.ToSwingTwist(LimbAxis, SwingQ, TwistQ);
				const float TwistDeg = FMath::RadiansToDegrees(TwistQ.GetAngle());
				if (TwistDeg > Report.MaxTwistBoneCounterRotDeg)
				{
					Report.MaxTwistBoneCounterRotDeg = TwistDeg;
					Report.WorstTwistBonePair = FString::Printf(TEXT("%s->%s"), *RefSkel.GetBoneName(ParentIdx).ToString(), *BStr);
					if (TwistDeg > Config.MaxAllowedTwistBoneCounterRotDeg)
					{
						FlaggedMeshBoneIndices.Add(b);
						FlaggedMeshBoneIndices.Add(ParentIdx);
					}
				}
			}

			// 2. Shoulder-Girdle / Clavicle Vertical Plunge ("giraffe neck" even when neck_01->head == 1.00x) & Bilateral Pec Skew
			if (NeckIdx != INDEX_NONE && HeadIdx != INDEX_NONE)
			{
				const double BindNeckLen = FVector::Dist(BindCS[NeckIdx].GetLocation(), BindCS[HeadIdx].GetLocation());
				const double LiveNeckLen = FVector::Dist(LiveCS[NeckIdx].GetLocation(), LiveCS[HeadIdx].GetLocation());
				if (BindNeckLen > 0.5)
				{
					Report.NeckSegmentLengthRatio = static_cast<float>(LiveNeckLen / BindNeckLen);
				}
			}

			FVector LiveUpCS = BindUpCS;
			FVector LiveLeftCS = BindLeftCS;
			if (PelvisIdx != INDEX_NONE && NeckIdx != INDEX_NONE)
			{
				const FVector LiveSpine = LiveCS[NeckIdx].GetLocation() - LiveCS[PelvisIdx].GetLocation();
				if (LiveSpine.Size() > 5.0) LiveUpCS = LiveSpine.GetSafeNormal();
			}
			if (ClavLIdx != INDEX_NONE && ClavRIdx != INDEX_NONE)
			{
				const FVector RawL = LiveCS[ClavLIdx].GetLocation() - LiveCS[ClavRIdx].GetLocation();
				const FVector OrthoL = (RawL - LiveUpCS * FVector::DotProduct(RawL, LiveUpCS)).GetSafeNormal();
				if (!OrthoL.IsNearlyZero()) LiveLeftCS = OrthoL;
			}

			// Use glenohumeral shoulder pivots (upperarm_l/r origins, whose position depends ONLY on spine+clavicle,
			// never on arm elevation!) to measure vertical plunge of the shoulder girdle below neck_01!
			const int32 ShldrL = (UpArmLIdx != INDEX_NONE) ? UpArmLIdx : ClavLIdx;
			const int32 ShldrR = (UpArmRIdx != INDEX_NONE) ? UpArmRIdx : ClavRIdx;
			if (NeckIdx != INDEX_NONE && ShldrL != INDEX_NONE && ShldrR != INDEX_NONE)
			{
				const FVector BindShldrMid = 0.5 * (BindCS[ShldrL].GetLocation() + BindCS[ShldrR].GetLocation());
				const FVector LiveShldrMid = 0.5 * (LiveCS[ShldrL].GetLocation() + LiveCS[ShldrR].GetLocation());
				const double BindDropCm = FVector::DotProduct(BindCS[NeckIdx].GetLocation() - BindShldrMid, BindUpCS);
				const double LiveDropCm = FVector::DotProduct(LiveCS[NeckIdx].GetLocation() - LiveShldrMid, LiveUpCS);
				const double PlungeCm = FMath::Max(0.0, LiveDropCm - BindDropCm);
				Report.ShoulderGirdleVerticalPlungeMm = static_cast<float>(PlungeCm * 10.0);
				Report.ShoulderGirdlePlungeTorsoRatio = static_cast<float>(PlungeCm / FMath::Max(15.0, BindTorsoLenCm));
				if (Report.ShoulderGirdlePlungeTorsoRatio > Config.MaxAllowedShoulderPlungeTorsoRatio)
				{
					FlaggedMeshBoneIndices.Add(ShldrL);
					FlaggedMeshBoneIndices.Add(ShldrR);
					if (ClavLIdx != INDEX_NONE) FlaggedMeshBoneIndices.Add(ClavLIdx);
					if (ClavRIdx != INDEX_NONE) FlaggedMeshBoneIndices.Add(ClavRIdx);
				}
			}

			// Bilateral pectoral helper symmetry (gated on symmetric clavicle heights within 8 mm so one-arm shrugs don't false-fire)
			bool bSymmetricGirdle = true;
			if (ShldrL != INDEX_NONE && ShldrR != INDEX_NONE)
			{
				const double LeftH = FVector::DotProduct(LiveCS[ShldrL].GetLocation(), LiveUpCS);
				const double RightH = FVector::DotProduct(LiveCS[ShldrR].GetLocation(), LiveUpCS);
				bSymmetricGirdle = (FMath::Abs(LeftH - RightH) <= 0.8);
			}
			if (bSymmetricGirdle && NeckIdx != INDEX_NONE)
			{
				const FVector MidOrigin = LiveCS[NeckIdx].GetLocation();
				const int32 PecLPairs[3] = {
					FindBoneCaseInsensitive(RefSkel, { TEXT("clavicle_pec_l"), TEXT("pec_l"), TEXT("breast_l"), TEXT("pp_LeftBreast") }),
					FindBoneCaseInsensitive(RefSkel, { TEXT("pp_LeftBreast") }),
					FindBoneCaseInsensitive(RefSkel, { TEXT("breast_l") })
				};
				const int32 PecRPairs[3] = {
					FindBoneCaseInsensitive(RefSkel, { TEXT("clavicle_pec_r"), TEXT("pec_r"), TEXT("breast_r"), TEXT("pp_RightBreast") }),
					FindBoneCaseInsensitive(RefSkel, { TEXT("pp_RightBreast") }),
					FindBoneCaseInsensitive(RefSkel, { TEXT("breast_r") })
				};
				for (int32 p = 0; p < 3; ++p)
				{
					const int32 PL = PecLPairs[p];
					const int32 PR = PecRPairs[p];
					if (PL == INDEX_NONE || PR == INDEX_NONE || PL == PR) continue;
					const FVector RelL = LiveCS[PL].GetLocation() - MidOrigin;
					const FVector RelR = LiveCS[PR].GetLocation() - MidOrigin;
					const FVector MirroredR = RelR - LiveLeftCS * (2.0 * FVector::DotProduct(RelR, LiveLeftCS));
					const float SkewMm = static_cast<float>(FVector::Dist(RelL, MirroredR) * 10.0);
					if (SkewMm > Report.BilateralPecAsymmetryMm)
					{
						Report.BilateralPecAsymmetryMm = SkewMm;
						if (SkewMm > Config.MaxAllowedBilateralPecSkewMm)
						{
							FlaggedMeshBoneIndices.Add(PL);
							FlaggedMeshBoneIndices.Add(PR);
						}
					}
				}
			}

			// 3. Synthetic 140-deg Limb ROM Corrective Liveness Check (non-destructive, restored on exit)
			if (Config.bRunSyntheticRomSweep &&
				PrimaryComp != nullptr &&
				!PrimaryComp->LeaderPoseComponent.IsValid() &&
				Report.TotalCorrectivePoseCount > 0 &&
				(Report.bHasMainAnimInstance || Report.bPostProcessInstanceActive))
			{
				// Check active curve names & helper translations before vs during a 110-deg arm + 85-deg thigh ROM test
				TSet<FName> AllPoseNames;
				for (UPoseAsset* PA : DiscoveredPoseAssets)
				{
					if (!IsValid(PA)) continue;
					for (const FName& PN : PA->GetPoseFNames()) AllPoseNames.Add(PN);
				}

				auto CountActivePoses = [&](USkeletalMeshComponent* C) -> int32
				{
					TSet<FName> ActiveSet;
					auto ScanInst = [&](UAnimInstance* Inst)
					{
						if (!IsValid(Inst)) return;
						TArray<FName> ActiveCurves;
						Inst->GetActiveCurveNames(EAnimCurveType::AttributeCurve, ActiveCurves);
						for (const FName& CN : ActiveCurves)
						{
							if (AllPoseNames.Contains(CN) && FMath::Abs(Inst->GetCurveValue(CN)) > 0.02f)
							{
								ActiveSet.Add(CN);
							}
						}
					};
					ScanInst(C->GetAnimInstance());
					ScanInst(C->PostProcessAnimInstance);
					return ActiveSet.Num();
				};

				const TArray<FTransform> SavedCS = PrimaryComp->GetComponentSpaceTransforms();
				TWeakObjectPtr<USkeletalMeshComponent> WeakComp(PrimaryComp);
				ON_SCOPE_EXIT
				{
					if (USkeletalMeshComponent* C = WeakComp.Get(); IsValid(C))
					{
						if (!WriteComponentSpaceTransformsAndRefreshFollowers(C, SavedCS))
						{
							FinalizeBoneTransformsAndRefreshFollowers(C, /*bMarkRenderDirty=*/true);
						}
						if (USkeletalMeshComponent* C2 = WeakComp.Get(); IsValid(C2))
						{
							if (IsValid(C2->PostProcessAnimInstance))
							{
								C2->PostProcessAnimInstance->UpdateAnimation(0.0f, false);
							}
							if (USkeletalMeshComponent* C3 = WeakComp.Get(); IsValid(C3))
							{
								C3->MarkRenderDynamicDataDirty();
							}
						}
					}
				};

				int32 MaxActiveInRom = CountActivePoses(PrimaryComp);
				float MaxHelperDispMm = 0.0f;

				// Drive PostProcessAnimInstance directly through UE 5.9 GetLinkedInputPoseNode()->CachedInputPose + ParallelEvaluateAnimation
				// (RefreshBoneTransforms overwrites ComponentSpaceTransforms from AnimScriptInstance/RefPose and skips when !bEnableAnimation).
				UAnimInstance* PPInst = PrimaryComp->PostProcessAnimInstance;
				if ((UpArmLIdx != INDEX_NONE || ThighLIdx != INDEX_NONE) &&
					SavedCS.Num() == RefSkel.GetNum() &&
					IsValid(PPInst) &&
					!PrimaryComp->GetDisablePostProcessBlueprint() &&
					PPInst->ParallelCanEvaluate(PrimaryMesh))
				{
					FAnimNode_LinkedInputPose* InputNode = PPInst->GetLinkedInputPoseNode();
					const FBoneContainer& ReqBones = PPInst->GetRequiredBonesOnAnyThread();
					if (InputNode && ReqBones.IsValid())
					{
						FCompactHeapPose SavedInputPose;
						FBlendedHeapCurve SavedInputCurve;
						const bool bHadPrevCachedInput = (InputNode->bIsCachedInputPoseInitialized != 0) && InputNode->CachedInputPose.IsValid();
						if (bHadPrevCachedInput)
						{
							SavedInputPose.CopyBonesFrom(InputNode->CachedInputPose);
							SavedInputCurve.CopyFrom(InputNode->CachedInputCurve);
						}
						TWeakObjectPtr<UAnimInstance> WeakPP(PPInst);
						ON_SCOPE_EXIT
						{
							if (UAnimInstance* LivePP = WeakPP.Get(); IsValid(LivePP))
							{
								if (FAnimNode_LinkedInputPose* RestoreInput = LivePP->GetLinkedInputPoseNode())
								{
									if (bHadPrevCachedInput && SavedInputPose.IsValid())
									{
										RestoreInput->CachedInputPose.CopyBonesFrom(SavedInputPose);
										RestoreInput->CachedInputCurve.CopyFrom(SavedInputCurve);
										RestoreInput->bIsCachedInputPoseInitialized = true;
									}
									else
									{
										RestoreInput->bIsCachedInputPoseInitialized = false;
									}
								}
							}
						};

						auto BuildLocalAtomsFromCS = [&](const TArray<FTransform>& InCS, TArray<FTransform>& OutLocal)
						{
							OutLocal.SetNum(RefSkel.GetNum());
							for (int32 b = 0; b < RefSkel.GetNum(); ++b)
							{
								const int32 P = RefSkel.GetParentIndex(b);
								OutLocal[b] = (P >= 0 && P < b) ? InCS[b].GetRelativeTransform(InCS[P]) : InCS[b];
							}
						};

						TSet<FName> UnionActiveRomPoses;
						auto EvaluatePPWithCSPose = [&](const TArray<FTransform>& InCS, TArray<FTransform>& OutEvaluatedCS)
						{
							UAnimInstance* LivePP = WeakPP.Get();
							if (!IsValid(LivePP)) return;
							FAnimNode_LinkedInputPose* LiveInput = LivePP->GetLinkedInputPoseNode();
							if (!LiveInput) return;

							TArray<FTransform> LocalAtoms;
							BuildLocalAtomsFromCS(InCS, LocalAtoms);

							FMemMark Mark(FMemStack::Get());
							FCompactPose InCompact;
							InCompact.ResetToRefPose(ReqBones);
							for (FCompactPoseBoneIndex PoseBoneIdx : InCompact.ForEachBoneIndex())
							{
								const int32 MeshBoneIdx = ReqBones.GetBoneIndicesArray().IsValidIndex(PoseBoneIdx.GetInt())
									? static_cast<int32>(ReqBones.MakeMeshPoseIndex(PoseBoneIdx).GetInt())
									: INDEX_NONE;
								if (LocalAtoms.IsValidIndex(MeshBoneIdx))
								{
									InCompact[PoseBoneIdx] = LocalAtoms[MeshBoneIdx];
								}
							}

							LiveInput->CachedInputPose.CopyBonesFrom(InCompact);
							LiveInput->CachedInputCurve.InitFrom(ReqBones);
							LiveInput->bIsCachedInputPoseInitialized = true;

							// UE 5.9: ForceParallelUpdate suppresses immediate proxy update inside UpdateAnimation, so call ParallelUpdateAnimation() explicitly.
							LivePP->UpdateAnimation(0.016f, false, UAnimInstance::EUpdateAnimationFlag::ForceParallelUpdate);
							if (!WeakPP.IsValid()) return;
							LivePP->ParallelUpdateAnimation();
							LivePP->PreEvaluateAnimation();
							if (!WeakPP.IsValid()) return;

							FCompactPose OutPose;
							OutPose.SetBoneContainer(&ReqBones);
							FBlendedHeapCurve OutCurve;
							OutCurve.InitFrom(ReqBones);
							UE::Anim::FHeapAttributeContainer OutAttrs;
							FParallelEvaluationData EvalData = { OutCurve, OutPose, OutAttrs };
							LivePP->ParallelEvaluateAnimation(false, PrimaryMesh, EvalData);

							for (const FName& PN : AllPoseNames)
							{
								if (FMath::Abs(OutCurve.Get(PN)) > 0.02f)
								{
									UnionActiveRomPoses.Add(PN);
								}
							}

							TArray<FTransform> OutLocal = LocalAtoms;
							for (FCompactPoseBoneIndex PoseBoneIdx : OutPose.ForEachBoneIndex())
							{
								const int32 MeshBoneIdx = ReqBones.GetBoneIndicesArray().IsValidIndex(PoseBoneIdx.GetInt())
									? static_cast<int32>(ReqBones.MakeMeshPoseIndex(PoseBoneIdx).GetInt())
									: INDEX_NONE;
								if (OutLocal.IsValidIndex(MeshBoneIdx))
								{
									OutLocal[MeshBoneIdx] = OutPose[PoseBoneIdx];
								}
							}
							OutEvaluatedCS.SetNum(RefSkel.GetNum());
							for (int32 b = 0; b < RefSkel.GetNum(); ++b)
							{
								const int32 P = RefSkel.GetParentIndex(b);
								OutEvaluatedCS[b] = (P >= 0 && P < b) ? (OutLocal[b] * OutEvaluatedCS[P]) : OutLocal[b];
							}
						};

						TArray<FTransform> BaseEvalCS;
						EvaluatePPWithCSPose(SavedCS, BaseEvalCS);

						auto RunSingleLimbRomPose = [&](int32 LimbRootIdx, const FVector& AxisCS, double AngleDeg)
						{
							if (LimbRootIdx == INDEX_NONE) return;
							TArray<FTransform> RomInputCS = SavedCS;
							const FVector Pivot = SavedCS[LimbRootIdx].GetLocation();
							const FQuat LimbRot(AxisCS.GetSafeNormal(), FMath::DegreesToRadians(AngleDeg));
							for (int32 b = LimbRootIdx; b < RefSkel.GetNum(); ++b)
							{
								if (b == LimbRootIdx || RefSkel.BoneIsChildOf(b, LimbRootIdx))
								{
									const FVector Rel = SavedCS[b].GetLocation() - Pivot;
									RomInputCS[b].SetLocation(Pivot + LimbRot.RotateVector(Rel));
									RomInputCS[b].SetRotation((LimbRot * SavedCS[b].GetRotation()).GetNormalized());
								}
							}
							TArray<FTransform> PostRomCS;
							EvaluatePPWithCSPose(RomInputCS, PostRomCS);
							if (BaseEvalCS.Num() == RefSkel.GetNum() && PostRomCS.Num() == RefSkel.GetNum())
							{
								for (int32 b = 1; b < RefSkel.GetNum(); ++b)
								{
									const FName BN = RefSkel.GetBoneName(b);
									if (!PoseAssetTranslatingBones.Contains(BN) && !IsCorrectiveHelperBoneName(BN.ToString())) continue;
									const int32 PIdx = RefSkel.GetParentIndex(b);
									if (PIdx < 0 || PIdx >= RefSkel.GetNum()) continue;
									const FVector BaseLocal = BaseEvalCS[PIdx].InverseTransformPosition(BaseEvalCS[b].GetLocation());
									const FVector RomLocal = PostRomCS[PIdx].InverseTransformPosition(PostRomCS[b].GetLocation());
									const float DispMm = static_cast<float>(FVector::Dist(BaseLocal, RomLocal) * 10.0);
									const float RotDeg = FMath::RadiansToDegrees(
										(BaseEvalCS[PIdx].GetRotation().Inverse() * BaseEvalCS[b].GetRotation()).AngularDistance(
										 PostRomCS[PIdx].GetRotation().Inverse() * PostRomCS[b].GetRotation()));
									MaxHelperDispMm = FMath::Max3(MaxHelperDispMm, DispMm, RotDeg * 0.1f);
								}
							}
						};

						// Test both upper-limb abduction/elevation (110 deg) and lower-limb hip flexion (+-85 deg)
						// so shoulder-, pectoral-, hip-, and glute-driven PoseAssets/RBF solvers are all exercised.
						RunSingleLimbRomPose(UpArmLIdx, BindFwdCS, 110.0);
						RunSingleLimbRomPose(ThighLIdx, BindLeftCS, 85.0);
						RunSingleLimbRomPose(ThighLIdx, BindLeftCS, -85.0);
						bRanSyntheticRomEvaluation = true;
						MaxActiveInRom = FMath::Max3(MaxActiveInRom, UnionActiveRomPoses.Num(), CountActivePoses(PrimaryComp));
					}
				}

				Report.ActiveCorrectivePoseCountInRom = MaxActiveInRom;
				Report.MaxCorrectiveRomDisplacementMm = MaxHelperDispMm;
			}
		}

		// Evaluate failure gates
		auto AddFailure = [&](const TCHAR* Code)
		{
			Report.FailureCodes.AddUnique(Code);
			if (Report.FailureCode == TEXT("NONE"))
			{
				Report.FailureCode = Code;
			}
		};

		if (Report.bPostProcessSkeletonMismatch)
		{
			AddFailure(TEXT("ANIM_POSTPROCESS_SKELETON_MISMATCH"));
		}
		if (Report.ClobberedLinkedGraphPinCount > 0)
		{
			AddFailure(TEXT("ANIM_LINKED_GRAPH_CDO_ZERO_PIN_CLOBBER"));
		}
		if (Report.StarvedSkeletonRetargetBoneCount > 0)
		{
			AddFailure(TEXT("ANIM_SKELETON_RETARGET_STARVES_CORRECTIVE_TRANSLATION"));
		}
		if (Config.bRunSyntheticRomSweep &&
			bRanSyntheticRomEvaluation &&
			PrimaryComp != nullptr &&
			!PrimaryComp->LeaderPoseComponent.IsValid() &&
			Report.TotalCorrectivePoseCount > 0 &&
			Report.bPostProcessInstanceActive &&
			(UpArmLIdx != INDEX_NONE || ThighLIdx != INDEX_NONE) &&
			Report.ActiveCorrectivePoseCountInRom == 0 &&
			Report.MaxCorrectiveRomDisplacementMm < 0.25f)
		{
			AddFailure(TEXT("ANIM_CORRECTIVE_RBF_OR_POSE_DEAD_IN_ROM"));
		}
		if (Report.MaxTwistBoneCounterRotDeg > Config.MaxAllowedTwistBoneCounterRotDeg)
		{
			AddFailure(TEXT("ANIM_TWIST_BONE_COUNTER_ROTATION_COLLAPSE"));
		}
		if (Report.ShoulderGirdlePlungeTorsoRatio > Config.MaxAllowedShoulderPlungeTorsoRatio ||
			Report.BilateralPecAsymmetryMm > Config.MaxAllowedBilateralPecSkewMm)
		{
			AddFailure(TEXT("ANIM_SHOULDER_GIRDLE_PLUNGE_OR_PEC_SKEW"));
		}

		Report.bPassed = (Report.FailureCodes.Num() == 0);

		if (!Config.OptionalDiagnosticStripPngPath.IsEmpty())
		{
			const int32 SafeRes = FMath::Clamp(Config.StripResolution, 192, 1024);
			if (ComposeAnimPipelineDiagnosticStripPng(
				Config.OptionalDiagnosticStripPngPath,
				SafeRes,
				&RefSkel,
				BindCS,
				LiveCS,
				FlaggedMeshBoneIndices,
				BindLeftCS,
				BindFwdCS,
				BindUpCS,
				Report))
			{
				Report.DiagnosticStripPngPath = Config.OptionalDiagnosticStripPngPath;
			}
		}

		Report.SummaryLog = FString::Printf(
			TEXT("[ADO AnimPipelineOptics] %s (Main=%s, PostProc=%s, ActivePP=%s): %s | ClobberedPins=%d StarvedRetargetBones=%d | PoseAssets=%d Poses=%d (ActiveROM=%d, Disp=%.2f mm) | MaxTwist=%.1f deg (%s) | GirdlePlunge=%.1f mm (%.1f%% torso) NeckRatio=%.3fx PecSkew=%.1f mm"),
			*Report.TargetName,
			Report.MainAnimClassName.IsEmpty() ? TEXT("none") : *Report.MainAnimClassName,
			Report.PostProcessAnimClassName.IsEmpty() ? TEXT("none") : *Report.PostProcessAnimClassName,
			Report.bPostProcessInstanceActive ? TEXT("true") : TEXT("false"),
			Report.bPassed ? TEXT("PASS") : *FString::Join(Report.FailureCodes, TEXT("+")),
			Report.ClobberedLinkedGraphPinCount,
			Report.StarvedSkeletonRetargetBoneCount,
			Report.DiscoveredPoseAssetCount,
			Report.TotalCorrectivePoseCount,
			Report.ActiveCorrectivePoseCountInRom,
			Report.MaxCorrectiveRomDisplacementMm,
			Report.MaxTwistBoneCounterRotDeg,
			Report.WorstTwistBonePair.IsEmpty() ? TEXT("none") : *Report.WorstTwistBonePair,
			Report.ShoulderGirdleVerticalPlungeMm,
			Report.ShoulderGirdlePlungeTorsoRatio * 100.0f,
			Report.NeckSegmentLengthRatio,
			Report.BilateralPecAsymmetryMm);

		return Report;
	}
}

#endif // ADO_WITH_ANIM_PIPELINE_OPTICS

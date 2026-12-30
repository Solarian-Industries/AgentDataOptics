// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ Multi-Stride Continuous Walk Hem Ratchet, Floor-Sag Step-Over, Lower-Leg Wrap & Dorsal-Instep Tunneling Optics Lens
// (ZERO UHT macros, ZERO ChaosCloth plugin link dependency, vendor-safe via ADO_NS / ADO_API).

#include "ADO/ADO_StrideRatchetOptics.h"

#if ADO_WITH_STRIDE_RATCHET_OPTICS

#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "Animation/AnimAttributes.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimSequenceBase.h"
#include "Animation/AnimSingleNodeInstance.h"
#include "Animation/AnimationPoseData.h"
#include "Animation/Skeleton.h"
#include "BoneContainer.h"
#include "BonePose.h"
#include "ClothLODData.h"
#include "ClothPhysicalMeshData.h"
#include "ClothingAsset.h"
#include "ClothingSimulationInterface.h"
#include "ClothingSystemRuntimeTypes.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkinnedAsset.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "Misc/App.h"
#include "Misc/MemStack.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "RHI.h"
#include "ReferenceSkeleton.h"
#include "SceneInterface.h"
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "Rendering/SkinWeightVertexBuffer.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UObject/UnrealType.h"

#if WITH_EDITOR
#include "MeshDescription.h"
#include "SkeletalMeshAttributes.h"
#endif

namespace ADO_NS
{
	namespace StrideRatchetInternal
	{
		struct FSkelLandmarks
		{
			FVector CharUp = FVector::ZAxisVector;
			FVector CharLeft = FVector::XAxisVector;
			FVector CharFwd = FVector::YAxisVector;
			int32 PelvisIdx = INDEX_NONE;
			int32 NeckIdx = INDEX_NONE;
			int32 ThighL = INDEX_NONE;
			int32 ThighR = INDEX_NONE;
			int32 CalfL = INDEX_NONE;
			int32 CalfR = INDEX_NONE;
			int32 FootL = INDEX_NONE;
			int32 FootR = INDEX_NONE;
			int32 BallL = INDEX_NONE;
			int32 BallR = INDEX_NONE;
		};

		struct FRawSkinnedSurface
		{
			int32 ActiveLOD = 0;
			TArray<FVector3f> RestPos;
			TArray<FVector3f> RestNormals;
			TArray<uint32> Indices;
			TArray<int32> DominantBoneIdx;
			TArray<TArray<TPair<int32, float>>> BoneWeights;
			TBitArray<> ValidMask;
			TBitArray<> IsClothSectionVert;
		};

		static void BuildRefBoneCS(const FReferenceSkeleton& RefSkel, TArray<FTransform>& OutBoneCS)
		{
			const TArray<FTransform>& LocalPose = RefSkel.GetRawRefBonePose();
			const int32 NumB = LocalPose.Num();
			OutBoneCS.SetNum(NumB);
			for (int32 b = 0; b < NumB; ++b)
			{
				const int32 P = RefSkel.GetParentIndex(b);
				OutBoneCS[b] = (P != INDEX_NONE && P < b) ? (LocalPose[b] * OutBoneCS[P]) : LocalPose[b];
			}
		}

		static bool IsLeftSideName(const FString& Low)
		{
			return Low.EndsWith(TEXT("_l")) || Low.EndsWith(TEXT(".l")) || Low.Contains(TEXT("left")) || Low.Contains(TEXT("_l_"));
		}

		static bool IsRightSideName(const FString& Low)
		{
			return Low.EndsWith(TEXT("_r")) || Low.EndsWith(TEXT(".r")) || Low.Contains(TEXT("right")) || Low.Contains(TEXT("_r_"));
		}

		static bool IsArmOrHeadBoneName(const FString& Low)
		{
			return Low.Contains(TEXT("clavicle")) || Low.Contains(TEXT("shoulder")) || Low.Contains(TEXT("upperarm")) ||
				Low.Contains(TEXT("lowerarm")) || Low.Contains(TEXT("forearm")) || Low.Contains(TEXT("hand")) ||
				Low.Contains(TEXT("wrist")) || Low.Contains(TEXT("thumb")) || Low.Contains(TEXT("index")) ||
				Low.Contains(TEXT("middle")) || Low.Contains(TEXT("ring")) || Low.Contains(TEXT("pinky")) ||
				Low.Contains(TEXT("neck")) || Low.Contains(TEXT("head"));
		}

		static bool IsLowerLegOrFootBoneName(const FString& Low, bool& bOutIsFoot)
		{
			bOutIsFoot = Low.Contains(TEXT("foot")) || Low.Contains(TEXT("ankle")) || Low.Contains(TEXT("ball")) || Low.Contains(TEXT("toe"));
			if (bOutIsFoot) return true;
			return Low.Contains(TEXT("calf")) || Low.Contains(TEXT("shin")) || Low.Contains(TEXT("lowerleg")) ||
				(Low.Contains(TEXT("leg")) && !Low.Contains(TEXT("upleg")) && !Low.Contains(TEXT("upperleg")));
		}

		static void ResolveLandmarks(const FReferenceSkeleton& RefSkel, const TArray<FTransform>& BoneCS, FSkelLandmarks& OutLM)
		{
			OutLM = FSkelLandmarks();
			const int32 NumB = FMath::Min(RefSkel.GetRawBoneNum(), BoneCS.Num());
			int32 NeckIdx = INDEX_NONE, ClavL = INDEX_NONE, ClavR = INDEX_NONE;
			for (int32 b = 0; b < NumB; ++b)
			{
				const FString Low = RefSkel.GetBoneName(b).ToString().ToLower();
				if (Low.Contains(TEXT("twist")) || Low.Contains(TEXT("ik_")) || Low.Contains(TEXT("vb_")) || Low.Contains(TEXT("corr"))) continue;

				if (OutLM.PelvisIdx == INDEX_NONE && (Low.Contains(TEXT("pelvis")) || Low.Contains(TEXT("hips")))) OutLM.PelvisIdx = b;
				if (NeckIdx == INDEX_NONE && (Low.Contains(TEXT("neck")) || Low.Contains(TEXT("head")))) NeckIdx = b;
				if (ClavL == INDEX_NONE && (Low.Contains(TEXT("clavicle")) || Low.Contains(TEXT("upperarm"))) && IsLeftSideName(Low)) ClavL = b;
				if (ClavR == INDEX_NONE && (Low.Contains(TEXT("clavicle")) || Low.Contains(TEXT("upperarm"))) && IsRightSideName(Low)) ClavR = b;

				if ((Low.Contains(TEXT("thigh")) || Low.Contains(TEXT("upleg")) || Low.Contains(TEXT("upperleg"))))
				{
					if (OutLM.ThighL == INDEX_NONE && IsLeftSideName(Low)) OutLM.ThighL = b;
					else if (OutLM.ThighR == INDEX_NONE && IsRightSideName(Low)) OutLM.ThighR = b;
				}
				if (Low.Contains(TEXT("calf")) || Low.Contains(TEXT("shin")) || Low.Contains(TEXT("lowerleg")) ||
					(Low.Contains(TEXT("leg")) && !Low.Contains(TEXT("upleg")) && !Low.Contains(TEXT("upperleg"))))
				{
					if (OutLM.CalfL == INDEX_NONE && IsLeftSideName(Low)) OutLM.CalfL = b;
					else if (OutLM.CalfR == INDEX_NONE && IsRightSideName(Low)) OutLM.CalfR = b;
				}
				if (Low.Contains(TEXT("foot")) || Low.Contains(TEXT("ankle")))
				{
					if (OutLM.FootL == INDEX_NONE && IsLeftSideName(Low)) OutLM.FootL = b;
					else if (OutLM.FootR == INDEX_NONE && IsRightSideName(Low)) OutLM.FootR = b;
				}
				if (Low.Contains(TEXT("ball")) || Low.Contains(TEXT("toe")))
				{
					if (OutLM.BallL == INDEX_NONE && IsLeftSideName(Low)) OutLM.BallL = b;
					else if (OutLM.BallR == INDEX_NONE && IsRightSideName(Low)) OutLM.BallR = b;
				}
			}

			if (OutLM.PelvisIdx != INDEX_NONE && NeckIdx != INDEX_NONE)
			{
				OutLM.NeckIdx = NeckIdx;
				const FVector U = (BoneCS[NeckIdx].GetTranslation() - BoneCS[OutLM.PelvisIdx].GetTranslation()).GetSafeNormal();
				if (!U.IsNearlyZero()) OutLM.CharUp = U;
			}
			if (ClavL != INDEX_NONE && ClavR != INDEX_NONE)
			{
				FVector L = BoneCS[ClavL].GetTranslation() - BoneCS[ClavR].GetTranslation();
				L -= OutLM.CharUp * FVector::DotProduct(L, OutLM.CharUp);
				if (!L.IsNearlyZero()) OutLM.CharLeft = L.GetSafeNormal();
			}
			else if (OutLM.ThighL != INDEX_NONE && OutLM.ThighR != INDEX_NONE)
			{
				FVector L = BoneCS[OutLM.ThighL].GetTranslation() - BoneCS[OutLM.ThighR].GetTranslation();
				L -= OutLM.CharUp * FVector::DotProduct(L, OutLM.CharUp);
				if (!L.IsNearlyZero()) OutLM.CharLeft = L.GetSafeNormal();
			}

			FVector F = FVector::CrossProduct(OutLM.CharUp, OutLM.CharLeft).GetSafeNormal();
			if (F.IsNearlyZero()) F = FVector::YAxisVector;
			if (OutLM.FootL != INDEX_NONE && OutLM.BallL != INDEX_NONE)
			{
				const FVector ToeDir = BoneCS[OutLM.BallL].GetTranslation() - BoneCS[OutLM.FootL].GetTranslation();
				if (FVector::DotProduct(ToeDir, F) < -0.25)
				{
					F = -F;
					OutLM.CharLeft = -OutLM.CharLeft;
				}
			}
			OutLM.CharFwd = F;
		}

		static bool ExtractRawSkinnedSurface(const USkinnedAsset* SkelMesh, int32 RequestedLod, FRawSkinnedSurface& OutSurf)
		{
			OutSurf = FRawSkinnedSurface();
			if (!SkelMesh) return false;

			if (const FSkeletalMeshRenderData* RD = SkelMesh->GetResourceForRendering(); RD && RD->LODRenderData.Num() > 0)
			{
				const int32 SafeLod = FMath::Clamp(RequestedLod, 0, RD->LODRenderData.Num() - 1);
				OutSurf.ActiveLOD = SafeLod;
				const FSkeletalMeshLODRenderData& LodRD = RD->LODRenderData[SafeLod];
				const FPositionVertexBuffer& PosVB = LodRD.StaticVertexBuffers.PositionVertexBuffer;
				const FStaticMeshVertexBuffer& SMVB = LodRD.StaticVertexBuffers.StaticMeshVertexBuffer;
				const FSkinWeightVertexBuffer* SkinVB = LodRD.GetSkinWeightVertexBuffer();
				const uint32 NumV = PosVB.GetNumVertices();
				const bool bCanReadPos = (!FPlatformProperties::RequiresCookedData() || PosVB.GetAllowCPUAccess());
				const bool bCanReadIdx = (LodRD.MultiSizeIndexContainer.IsIndexBufferValid() &&
					(!FPlatformProperties::RequiresCookedData() || LodRD.MultiSizeIndexContainer.GetIndexBuffer()->GetNeedsCPUAccess()));

				if (bCanReadPos && bCanReadIdx && NumV >= 3)
				{
					OutSurf.RestPos.SetNumUninitialized(NumV);
					OutSurf.RestNormals.Init(FVector3f::ZeroVector, NumV);
					OutSurf.DominantBoneIdx.Init(0, NumV);
					OutSurf.BoneWeights.SetNum(NumV);
					OutSurf.ValidMask.Init(false, NumV);
					OutSurf.IsClothSectionVert.Init(false, NumV);

					const bool bCanReadNorm = (SMVB.GetNumVertices() == NumV) && (!FPlatformProperties::RequiresCookedData() || SMVB.GetAllowCPUAccess());
					const bool bCanReadSkin = (SkinVB && SkinVB->GetNumVertices() == NumV) && (!FPlatformProperties::RequiresCookedData() || SkinVB->GetNeedsCPUAccess());
					const uint32 MaxInf = bCanReadSkin ? SkinVB->GetMaxBoneInfluences() : 0;

					for (uint32 v = 0; v < NumV; ++v)
					{
						OutSurf.RestPos[v] = PosVB.VertexPosition(v);
						if (bCanReadNorm)
						{
							const FVector4f TZ = SMVB.VertexTangentZ(v);
							OutSurf.RestNormals[v] = FVector3f(TZ.X, TZ.Y, TZ.Z).GetSafeNormal();
						}
					}

					const FRawStaticIndexBuffer16or32Interface* IB = LodRD.MultiSizeIndexContainer.GetIndexBuffer();
					const int32 NumIdx = IB ? IB->Num() : 0;
					for (const FSkelMeshRenderSection& Sec : LodRD.RenderSections)
					{
						if (Sec.bDisabled || Sec.NumTriangles == 0) continue;
						const bool bSecHasCloth = (Sec.CorrespondClothAssetIndex != INDEX_NONE);
						for (uint32 lv = 0; lv < Sec.NumVertices; ++lv)
						{
							const uint32 gv = Sec.BaseVertexIndex + lv;
							if (gv >= NumV) continue;
							OutSurf.ValidMask[gv] = true;
							if (bSecHasCloth) OutSurf.IsClothSectionVert[gv] = true;
							if (bCanReadSkin)
							{
								float BestW = -1.0f;
								for (uint32 inf = 0; inf < MaxInf; ++inf)
								{
									const uint16 RawW = SkinVB->GetBoneWeight(gv, inf);
									if (RawW == 0) continue;
									const float W = static_cast<float>(RawW) / 65535.0f;
									const uint16 SecBone = SkinVB->GetBoneIndex(gv, inf);
									if (!Sec.BoneMap.IsValidIndex(SecBone)) continue;
									const int32 MeshBone = Sec.BoneMap[SecBone];
									OutSurf.BoneWeights[gv].Emplace(MeshBone, W);
									if (W > BestW)
									{
										BestW = W;
										OutSurf.DominantBoneIdx[gv] = MeshBone;
									}
								}
							}
						}

						const uint32 EndI = Sec.BaseIndex + Sec.NumTriangles * 3u;
						if (EndI > static_cast<uint32>(NumIdx)) continue;
						for (uint32 idx = Sec.BaseIndex; idx + 2u < EndI; idx += 3u)
						{
							const uint32 i0 = IB->Get(idx), i1 = IB->Get(idx + 1u), i2 = IB->Get(idx + 2u);
							if (i0 < NumV && i1 < NumV && i2 < NumV)
							{
								OutSurf.Indices.Add(i0);
								OutSurf.Indices.Add(i1);
								OutSurf.Indices.Add(i2);
							}
						}
					}
					if (OutSurf.Indices.Num() >= 3) return true;
				}
			}

#if WITH_EDITOR
			if (const USkeletalMesh* AsSkelMesh = Cast<USkeletalMesh>(SkelMesh))
			{
				const int32 SafeLod = FMath::Clamp(RequestedLod, 0, FMath::Max(0, AsSkelMesh->GetLODNum() - 1));
				OutSurf.ActiveLOD = SafeLod;
				if (AsSkelMesh->IsValidLODIndex(SafeLod) && AsSkelMesh->HasMeshDescription(SafeLod))
				{
					if (const FMeshDescription* MD = AsSkelMesh->GetMeshDescription(SafeLod); MD && !MD->IsEmpty())
				{
					FSkeletalMeshConstAttributes Attrs(*MD);
					const TVertexAttributesConstRef<FVector3f> VPos = Attrs.GetVertexPositions();
					const FSkinWeightsVertexAttributesConstRef SkinRef = Attrs.GetVertexSkinWeights();
					if (VPos.IsValid())
					{
						const int32 ArrLen = MD->Vertices().GetArraySize();
						OutSurf.RestPos.Init(FVector3f::ZeroVector, ArrLen);
						OutSurf.RestNormals.Init(FVector3f::ZeroVector, ArrLen);
						OutSurf.DominantBoneIdx.Init(0, ArrLen);
						OutSurf.BoneWeights.SetNum(ArrLen);
						OutSurf.ValidMask.Init(false, ArrLen);
						OutSurf.IsClothSectionVert.Init(false, ArrLen);

						for (const FVertexID VID : MD->Vertices().GetElementIDs())
						{
							const int32 idx = VID.GetValue();
							OutSurf.RestPos[idx] = VPos[VID];
							OutSurf.ValidMask[idx] = true;
							if (SkinRef.IsValid())
							{
								float BestW = -1.0f;
								for (const UE::AnimationCore::FBoneWeight BW : SkinRef.Get(VID))
								{
									const int32 BIdx = static_cast<int32>(BW.GetBoneIndex());
									const float W = BW.GetWeight();
									if (W > 0.0f)
									{
										OutSurf.BoneWeights[idx].Emplace(BIdx, W);
										if (W > BestW) { BestW = W; OutSurf.DominantBoneIdx[idx] = BIdx; }
									}
								}
							}
						}
						for (const FTriangleID TID : MD->Triangles().GetElementIDs())
						{
							const TArrayView<const FVertexInstanceID> TI = MD->GetTriangleVertexInstances(TID);
							if (TI.Num() == 3)
							{
								const int32 i0 = MD->GetVertexInstanceVertex(TI[0]).GetValue();
								const int32 i1 = MD->GetVertexInstanceVertex(TI[1]).GetValue();
								const int32 i2 = MD->GetVertexInstanceVertex(TI[2]).GetValue();
								OutSurf.Indices.Add(static_cast<uint32>(i0));
								OutSurf.Indices.Add(static_cast<uint32>(i1));
								OutSurf.Indices.Add(static_cast<uint32>(i2));
								const FVector3f AN = FVector3f::CrossProduct(OutSurf.RestPos[i2] - OutSurf.RestPos[i0], OutSurf.RestPos[i1] - OutSurf.RestPos[i0]);
								if (!AN.ContainsNaN())
								{
									OutSurf.RestNormals[i0] += AN;
									OutSurf.RestNormals[i1] += AN;
									OutSurf.RestNormals[i2] += AN;
								}
							}
						}
						for (FVector3f& N : OutSurf.RestNormals) N = N.GetSafeNormal();
						return OutSurf.Indices.Num() >= 3;
					}
					}
				}
			}
#endif
			return false;
		}

		static bool EvaluateAnimSequencePoseCS(
			UAnimSequenceBase* AnimAsset,
			const USkinnedAsset* TargetMesh,
			double TimeSec,
			TArray<FTransform>& OutBoneCS)
		{
			if (!IsValid(AnimAsset) || !IsValid(TargetMesh)) return false;
			USkeleton* Skel = const_cast<USkeleton*>(TargetMesh->GetSkeleton() ? TargetMesh->GetSkeleton() : AnimAsset->GetSkeleton());
			if (!IsValid(Skel)) return false;

			const FReferenceSkeleton& MeshRefSkel = TargetMesh->GetRefSkeleton();
			BuildRefBoneCS(MeshRefSkel, OutBoneCS);
			const int32 NumMeshBones = MeshRefSkel.GetRawBoneNum();
			if (NumMeshBones == 0) return false;

			FMemMark Mark(FMemStack::Get());
			TArray<FBoneIndexType> ReqBones;
			const FReferenceSkeleton& SkelRef = Skel->GetReferenceSkeleton();
			ReqBones.Reserve(SkelRef.GetNum());
			for (int32 i = 0; i < SkelRef.GetNum(); ++i)
			{
				ReqBones.Add(static_cast<FBoneIndexType>(i));
			}

			FBoneContainer BoneContainer(ReqBones, UE::Anim::FCurveFilterSettings(UE::Anim::ECurveFilterMode::DisallowAll), *Skel);
			BoneContainer.SetUseRAWData(false);

			FCompactPose CompactPose;
			CompactPose.SetBoneContainer(&BoneContainer);
			FBlendedCurve Curve;
			Curve.InitFrom(BoneContainer);
			UE::Anim::FStackAttributeContainer Attrs;
			FAnimationPoseData PoseData(CompactPose, Curve, Attrs);

			const double ClipLen = FMath::Max(static_cast<double>(AnimAsset->GetPlayLength()), 0.01);
			const double WrappedT = (TimeSec <= ClipLen + 1.0e-4)
				? FMath::Clamp(TimeSec, 0.0, ClipLen)
				: FMath::Clamp(FMath::Fmod(TimeSec, ClipLen), 0.0, ClipLen);
			FAnimExtractContext ExtractCtx(WrappedT, false);
			AnimAsset->GetAnimationPose(PoseData, ExtractCtx);

			TArray<FTransform> LocalMeshPose = MeshRefSkel.GetRawRefBonePose();
			for (FCompactPoseBoneIndex CPIdx : CompactPose.ForEachBoneIndex())
			{
				const int32 SkelBoneIdx = BoneContainer.GetSkeletonIndex(CPIdx);
				if (SkelBoneIdx == INDEX_NONE || !SkelRef.IsValidIndex(SkelBoneIdx)) continue;
				const FName BName = SkelRef.GetBoneName(SkelBoneIdx);
				const int32 MeshBoneIdx = MeshRefSkel.FindBoneIndex(BName);
				if (MeshBoneIdx != INDEX_NONE && LocalMeshPose.IsValidIndex(MeshBoneIdx))
				{
					LocalMeshPose[MeshBoneIdx] = CompactPose[CPIdx];
				}
			}

			OutBoneCS.SetNum(NumMeshBones);
			for (int32 b = 0; b < NumMeshBones; ++b)
			{
				const int32 P = MeshRefSkel.GetParentIndex(b);
				OutBoneCS[b] = (P != INDEX_NONE && P < b) ? (LocalMeshPose[b] * OutBoneCS[P]) : LocalMeshPose[b];
			}
			return true;
		}

		static void SkinRawSurfaceToSpace(
			const FRawSkinnedSurface& Surf,
			const USkinnedAsset* SkelMesh,
			const TArray<FTransform>& BoneCS,
			const FTransform& CompToTargetSpace,
			TArray<FVector3f>& OutPos,
			TArray<FVector3f>& OutNormals)
		{
			const int32 NumV = Surf.RestPos.Num();
			OutPos = Surf.RestPos;
			OutNormals = Surf.RestNormals;
			if (!SkelMesh || NumV == 0) return;

			const TArray<FMatrix44f>& RefInv = SkelMesh->GetRefBasesInvMatrix();
			const int32 NumB = FMath::Min(BoneCS.Num(), RefInv.Num());
			TArray<FMatrix44f> RefToEval;
			if (NumB > 0)
			{
				RefToEval.SetNumUninitialized(NumB);
				for (int32 b = 0; b < NumB; ++b)
				{
					RefToEval[b] = RefInv[b] * FMatrix44f(BoneCS[b].ToMatrixWithScale());
				}
			}

			const bool bTransformSpace = !CompToTargetSpace.Equals(FTransform::Identity, 1.0e-4) && !CompToTargetSpace.ContainsNaN();
			for (int32 v = 0; v < NumV; ++v)
			{
				if (!Surf.ValidMask[v] || Surf.RestPos[v].ContainsNaN()) continue;
				FVector3f P = Surf.RestPos[v];
				FVector3f N = Surf.RestNormals[v];
				if (RefToEval.Num() > 0 && Surf.BoneWeights[v].Num() > 0)
				{
					FVector3f AccP = FVector3f::ZeroVector;
					FVector3f AccN = FVector3f::ZeroVector;
					float SumW = 0.0f;
					for (const TPair<int32, float>& BW : Surf.BoneWeights[v])
					{
						if (RefToEval.IsValidIndex(BW.Key) && BW.Value > 0.0f)
						{
							AccP += RefToEval[BW.Key].TransformPosition(P) * BW.Value;
							AccN += RefToEval[BW.Key].TransformVector(N) * BW.Value;
							SumW += BW.Value;
						}
					}
					if (SumW > 1.0e-4f)
					{
						P = AccP / SumW;
						N = (AccN / SumW).GetSafeNormal();
					}
				}
				if (P.ContainsNaN()) continue;
				if (bTransformSpace)
				{
					P = FVector3f(CompToTargetSpace.TransformPosition(FVector(P)));
					N = FVector3f(CompToTargetSpace.TransformVectorNoScale(FVector(N)).GetSafeNormal());
				}
				OutPos[v] = P;
				OutNormals[v] = N;
			}
		}

		static void ResolveLiveSkinnedPoseCS(
			const USkinnedMeshComponent* Comp,
			const USkinnedAsset* SkelMesh,
			const TArray<FTransform>& FallbackBodyCS,
			const USkinnedAsset* FallbackBodyMesh,
			const FTransform& FallbackBodyToComp,
			TArray<FTransform>& OutBoneCS)
		{
			if (!SkelMesh)
			{
				OutBoneCS.Reset();
				return;
			}
			const FReferenceSkeleton& RefSkel = SkelMesh->GetRefSkeleton();
			const int32 NumBones = RefSkel.GetRawBoneNum();
			BuildRefBoneCS(RefSkel, OutBoneCS);
			if (NumBones <= 0) return;

			if (IsValid(Comp) && Comp->GetNumComponentSpaceTransforms() >= NumBones)
			{
				const TArray<FTransform>& CompCS = Comp->GetComponentSpaceTransforms();
				for (int32 b = 0; b < NumBones; ++b)
				{
					if (!CompCS[b].ContainsNaN()) OutBoneCS[b] = CompCS[b];
				}
				return;
			}

			const TArray<FTransform>& RefLocal = RefSkel.GetRawRefBonePose();
			if (IsValid(Comp) && Comp->LeaderPoseComponent.IsValid())
			{
				if (const USkinnedMeshComponent* Leader = Comp->LeaderPoseComponent.Get();
					IsValid(Leader) && Leader->GetNumComponentSpaceTransforms() > 0)
				{
					const TArray<FTransform>& LeaderCS = Leader->GetComponentSpaceTransforms();
					const TArray<int32>& LeaderMap = Comp->GetLeaderBoneMap();
					const FTransform LeaderToComp = Leader->GetComponentTransform().GetRelativeTransform(Comp->GetComponentTransform());
					if (!LeaderToComp.ContainsNaN())
					{
						for (int32 b = 0; b < NumBones; ++b)
						{
							const int32 LIdx = LeaderMap.IsValidIndex(b) ? LeaderMap[b] : INDEX_NONE;
							if (LeaderCS.IsValidIndex(LIdx) && !LeaderCS[LIdx].ContainsNaN())
							{
								FTransform Mapped = LeaderCS[LIdx] * LeaderToComp;
								Mapped.NormalizeRotation();
								if (!Mapped.ContainsNaN())
								{
									OutBoneCS[b] = Mapped;
									continue;
								}
							}
							const int32 P = RefSkel.GetParentIndex(b);
							if (P != INDEX_NONE && P < b && RefLocal.IsValidIndex(b))
							{
								OutBoneCS[b] = RefLocal[b] * OutBoneCS[P];
								OutBoneCS[b].NormalizeRotation();
							}
						}
						return;
					}
				}
			}

			if (FallbackBodyMesh && FallbackBodyCS.Num() > 0 && !FallbackBodyToComp.ContainsNaN())
			{
				const FReferenceSkeleton& BodyRef = FallbackBodyMesh->GetRefSkeleton();
				for (int32 b = 0; b < NumBones; ++b)
				{
					const int32 BodyIdx = BodyRef.FindBoneIndex(RefSkel.GetBoneName(b));
					if (FallbackBodyCS.IsValidIndex(BodyIdx) && !FallbackBodyCS[BodyIdx].ContainsNaN())
					{
						FTransform Mapped = FallbackBodyCS[BodyIdx] * FallbackBodyToComp;
						Mapped.NormalizeRotation();
						if (!Mapped.ContainsNaN())
						{
							OutBoneCS[b] = Mapped;
							continue;
						}
					}
					const int32 P = RefSkel.GetParentIndex(b);
					if (P != INDEX_NONE && P < b && RefLocal.IsValidIndex(b))
					{
						OutBoneCS[b] = RefLocal[b] * OutBoneCS[P];
						OutBoneCS[b].NormalizeRotation();
					}
				}
			}
		}

		// Reprojects live FClothSimulData onto mapped render mesh vertices (matching UE 5.9 GpuSkinCacheComputeShader.usf),
		// working identically in both Live GPU and -NullRHI!
		static bool ReconstructMappedRenderClothFromLiveSim(
			const USkeletalMesh* GarmentMesh,
			int32 ActiveLod,
			const TMap<int32, FClothSimulData>& SimMap,
			TArray<FVector3f>& InOutRenderPos)
		{
			if (!GarmentMesh || SimMap.Num() == 0) return false;
			const FSkeletalMeshRenderData* RD = GarmentMesh->GetResourceForRendering();
			if (!RD || !RD->LODRenderData.IsValidIndex(ActiveLod)) return false;
			const FSkeletalMeshLODRenderData& LodRD = RD->LODRenderData[ActiveLod];

			bool bReprojectedAny = false;
			for (const FSkelMeshRenderSection& Sec : LodRD.RenderSections)
			{
				if (Sec.bDisabled || Sec.CorrespondClothAssetIndex == INDEX_NONE) continue;
				const int32 RawClothIdx = Sec.CorrespondClothAssetIndex;
				const FClothSimulData* Sim = SimMap.Find(RawClothIdx);
				if (!Sim || Sim->Positions.Num() < 3 || Sim->Normals.Num() != Sim->Positions.Num() ||
					Sim->ComponentRelativeTransform.ContainsNaN())
				{
					continue;
				}
				// UE 5.9 GPUSkinCache.cpp:2440-2443 indexes ClothMappingDataLODs[ActiveLod - Sim->LODIndex]
				const int32 ClothLODBias = (Sim->LODIndex != INDEX_NONE) ? (ActiveLod - Sim->LODIndex) : 0;
				if (ClothLODBias < 0) continue;

				if (!Sec.ClothMappingDataLODs.IsValidIndex(ClothLODBias) ||
					Sec.ClothMappingDataLODs[ClothLODBias].Num() < static_cast<int32>(Sec.NumVertices))
				{
					if (ClothLODBias == 0 && Sim->Positions.Num() == static_cast<int32>(Sec.NumVertices))
					{
						for (uint32 lv = 0; lv < Sec.NumVertices; ++lv)
						{
							const int32 gv = static_cast<int32>(Sec.BaseVertexIndex + lv);
							if (!InOutRenderPos.IsValidIndex(gv) || Sim->Positions[lv].ContainsNaN()) continue;
							const FVector CompP = Sim->ComponentRelativeTransform.TransformPosition(FVector(Sim->Positions[lv]));
							if (!CompP.ContainsNaN())
							{
								InOutRenderPos[gv] = FVector3f(CompP);
								bReprojectedAny = true;
							}
						}
					}
					continue;
				}
				const TArray<FMeshToMeshVertData>& Mapping = Sec.ClothMappingDataLODs[ClothLODBias];
				const uint32 NumInf = FMath::Max(1u, static_cast<uint32>(Mapping.Num()) / Sec.NumVertices);
				const int32 NumSimV = Sim->Positions.Num();

				for (uint32 lv = 0; lv < Sec.NumVertices; ++lv)
				{
					const int32 gv = static_cast<int32>(Sec.BaseVertexIndex + lv);
					if (!InOutRenderPos.IsValidIndex(gv)) continue;

					FVector AccSim = FVector::ZeroVector;
					double WSum = 0.0;
					double BlendAccum = 0.0;
					double SlotWeightSum = 0.0;

					for (uint32 ci = 0; ci < NumInf; ++ci)
					{
						const FMeshToMeshVertData& Entry = Mapping[lv * NumInf + ci];
						const float W = (NumInf > 1) ? Entry.Weight : 1.0f;
						if (!FMath::IsFinite(W) || W <= 1.0e-5f) continue;
						SlotWeightSum += static_cast<double>(W);
						if (Entry.SourceMeshVertIndices[3] >= 0xFFFF) continue;

						const int32 I0 = Entry.SourceMeshVertIndices[0];
						const int32 I1 = Entry.SourceMeshVertIndices[1];
						const int32 I2 = Entry.SourceMeshVertIndices[2];
						if (I0 >= NumSimV || I1 >= NumSimV || I2 >= NumSimV) continue;

						const FVector4f& PB = Entry.PositionBaryCoordsAndDist;
						if (PB.ContainsNaN() || !FMath::IsFinite(PB.W) ||
							Sim->Positions[I0].ContainsNaN() || Sim->Positions[I1].ContainsNaN() || Sim->Positions[I2].ContainsNaN() ||
							Sim->Normals[I0].ContainsNaN() || Sim->Normals[I1].ContainsNaN() || Sim->Normals[I2].ContainsNaN())
						{
							continue;
						}

						// Sim->Positions are in ReferenceBoneSpace; Sim->Normals already carry Chaos's flipped sign (-PhysMesh.Normals)
						const FVector A = Sim->ComponentRelativeTransform.TransformPosition(FVector(Sim->Positions[I0]));
						const FVector B = Sim->ComponentRelativeTransform.TransformPosition(FVector(Sim->Positions[I1]));
						const FVector C = Sim->ComponentRelativeTransform.TransformPosition(FVector(Sim->Positions[I2]));
						const FVector NA = Sim->ComponentRelativeTransform.TransformVectorNoScale(FVector(Sim->Normals[I0]));
						const FVector NB = Sim->ComponentRelativeTransform.TransformVectorNoScale(FVector(Sim->Normals[I1]));
						const FVector NC = Sim->ComponentRelativeTransform.TransformVectorNoScale(FVector(Sim->Normals[I2]));

						const double BZ = 1.0 - static_cast<double>(PB.X) - static_cast<double>(PB.Y);
						const FVector SimP =
							static_cast<double>(PB.X) * (A + NA * static_cast<double>(PB.W)) +
							static_cast<double>(PB.Y) * (B + NB * static_cast<double>(PB.W)) +
							BZ * (C + NC * static_cast<double>(PB.W));
						if (SimP.ContainsNaN()) continue;

						const double SimBlend = FMath::Clamp(1.0 - static_cast<double>(Entry.SourceMeshVertIndices[3]) / 65535.0, 0.0, 1.0);
						AccSim += SimP * static_cast<double>(W);
						WSum += static_cast<double>(W);
						BlendAccum += static_cast<double>(W) * SimBlend;
					}

					if (WSum > 1.0e-5)
					{
						const FVector ReprojP = AccSim / WSum;
						const double ClothWeight = FMath::Clamp(BlendAccum / FMath::Max(1.0, SlotWeightSum), 0.0, 1.0);
						const FVector Blended = FMath::Lerp(FVector(InOutRenderPos[gv]), ReprojP, ClothWeight);
						if (!Blended.ContainsNaN())
						{
							InOutRenderPos[gv] = FVector3f(Blended);
							bReprojectedAny = true;
						}
					}
				}
			}
			return bReprojectedAny;
		}

		// Detect inner lining vertices on double-walled garments so hem width & elevation measure the outer garment shell.
		static void MarkInnerDoubleWallVertices(
			const TArray<FVector3f>& RestPos,
			const TArray<FVector3f>& RestNormals,
			const TBitArray<>& ValidMask,
			const FVector& UpAxis,
			TBitArray<>& OutIsInner)
		{
			const int32 NumV = RestPos.Num();
			OutIsInner.Init(false, NumV);
			if (NumV < 16 || RestNormals.Num() != NumV) return;

			TMap<FIntVector, TArray<int32>> Grid;
			constexpr float Cell = 0.75f;
			const float Inv = 1.0f / Cell;
			FVector Cent = FVector::ZeroVector;
			int32 ValidC = 0;
			for (int32 v = 0; v < NumV; ++v)
			{
				if (!ValidMask[v] || RestPos[v].ContainsNaN() || RestPos[v].GetAbsMax() > 1.0e5f) continue;
				const FVector3f& P = RestPos[v];
				Grid.FindOrAdd(FIntVector(FMath::FloorToInt32(P.X * Inv), FMath::FloorToInt32(P.Y * Inv), FMath::FloorToInt32(P.Z * Inv))).Add(v);
				Cent += FVector(P);
				++ValidC;
			}
			if (ValidC > 0) Cent /= static_cast<double>(ValidC);

			for (int32 v = 0; v < NumV; ++v)
			{
				if (!ValidMask[v] || RestPos[v].ContainsNaN() || RestNormals[v].IsNearlyZero()) continue;
				const FVector3f& Pv = RestPos[v];
				const FVector3f& Nv = RestNormals[v];
				const FIntVector C(FMath::FloorToInt32(Pv.X * Inv), FMath::FloorToInt32(Pv.Y * Inv), FMath::FloorToInt32(Pv.Z * Inv));
				for (int32 dz = -1; dz <= 1 && !OutIsInner[v]; ++dz)
				{
					for (int32 dy = -1; dy <= 1 && !OutIsInner[v]; ++dy)
					{
						for (int32 dx = -1; dx <= 1 && !OutIsInner[v]; ++dx)
						{
							const TArray<int32>* Bucket = Grid.Find(C + FIntVector(dx, dy, dz));
							if (!Bucket) continue;
							for (const int32 u : *Bucket)
							{
								if (u == v) continue;
								const FVector3f& Pu = RestPos[u];
								const FVector3f& Nu = RestNormals[u];
								if (FVector3f::DotProduct(Nv, Nu) > -0.60f) continue;
								const float D2 = FVector3f::DistSquared(Pv, Pu);
								if (D2 < 0.015f * 0.015f || D2 > 0.70f * 0.70f) continue;
								FVector Radial = FVector(Pv) - Cent;
								Radial -= UpAxis * FVector::DotProduct(Radial, UpAxis);
								if (!Radial.IsNearlyZero())
								{
									Radial.Normalize();
									if (FVector::DotProduct(FVector(Nv), Radial) < -0.15 &&
										FVector::DotProduct(FVector(Nu), Radial) > 0.15)
									{
										OutIsInner[v] = true;
										break;
									}
								}
							}
						}
					}
				}
			}
		}

		// Detect bifurcated trousers (two separate left & right leg tubes separated across midline at lower-garment height)
		static bool DetectBifurcatedTrouserTubes(
			const TArray<FVector3f>& RestPos,
			const TArray<uint32>& Indices,
			const TBitArray<>& OuterGarmentMask,
			const FVector& CharUp,
			const FVector& CharLeft,
			double GarmentMinZ,
			double GarmentMaxZ)
		{
			const double SpanZ = GarmentMaxZ - GarmentMinZ;
			if (SpanZ < 20.0) return false;
			const double SliceZ = GarmentMinZ + SpanZ * 0.22;

			TArray<FVector2D> CrossPts;
			const int32 NumV = RestPos.Num();
			for (int32 i = 0; i + 2 < Indices.Num(); i += 3)
			{
				const uint32 u0 = Indices[i], u1 = Indices[i + 1], u2 = Indices[i + 2];
				if (u0 >= static_cast<uint32>(NumV) || u1 >= static_cast<uint32>(NumV) || u2 >= static_cast<uint32>(NumV)) continue;
				if (!OuterGarmentMask[u0] && !OuterGarmentMask[u1] && !OuterGarmentMask[u2]) continue;
				const FVector P[3] = { FVector(RestPos[u0]), FVector(RestPos[u1]), FVector(RestPos[u2]) };
				const double Z[3] = { FVector::DotProduct(P[0], CharUp), FVector::DotProduct(P[1], CharUp), FVector::DotProduct(P[2], CharUp) };
				for (int32 e = 0; e < 3; ++e)
				{
					const int32 n = (e + 1) % 3;
					if ((Z[e] <= SliceZ && Z[n] >= SliceZ) || (Z[n] <= SliceZ && Z[e] >= SliceZ))
					{
						const double Den = Z[n] - Z[e];
						const double T = (FMath::Abs(Den) > 1.0e-6) ? FMath::Clamp((SliceZ - Z[e]) / Den, 0.0, 1.0) : 0.5;
						const FVector Hit = FMath::Lerp(P[e], P[n], T);
						CrossPts.Emplace(FVector::DotProduct(Hit, CharLeft), 0.0);
					}
				}
			}
			if (CrossPts.Num() < 12) return false;

			int32 LeftTubePts = 0, RightTubePts = 0, MidGapPts = 0;
			for (const FVector2D& Pt : CrossPts)
			{
				if (Pt.X > 2.2) ++LeftTubePts;
				else if (Pt.X < -2.2) ++RightTubePts;
				else ++MidGapPts;
			}
			// Wait: an A-line skirt also has zero points at Lat in [-2.2, 2.2] on its left/right edges,
			// EXCEPT an A-line skirt crosses Lat = 0 at its FRONT and BACK walls!
			// So MidGapPts == 0 ONLY when no front or back garment wall crosses the sagittal midline at SliceZ (i.e., bifurcated trouser legs!).
			return (LeftTubePts >= 6 && RightTubePts >= 6 && MidGapPts == 0);
		}

		static float PercentileSorted(const TArray<float>& Sorted, float Quantile)
		{
			if (Sorted.Num() == 0) return 0.0f;
			const float IdxF = FMath::Clamp(Quantile, 0.0f, 1.0f) * static_cast<float>(Sorted.Num() - 1);
			const int32 I0 = FMath::FloorToInt32(IdxF);
			const int32 I1 = FMath::Min(Sorted.Num() - 1, I0 + 1);
			return FMath::Lerp(Sorted[I0], Sorted[I1], IdxF - static_cast<float>(I0));
		}

		static void RenderStrideSnapshotPanel(
			TArray<FColor>& Canvas,
			int32 CanvasW,
			int32 CanvasH,
			int32 PanelX,
			int32 PanelY,
			int32 PanelRes,
			const TArray<FVector3f>& BodyPos,
			const TArray<uint32>& BodyIdx,
			const TBitArray<>& BodyDrawMask,
			const TArray<FVector3f>& GarmentPos,
			const TArray<uint32>& GarmentIdx,
			const TBitArray<>& GarmentDrawMask,
			const TArray<int32>& HemVertices,
			double DetectedFloorZ,
			double BaselineHemAbsZ,
			const FVector& ViewCenter,
			double HalfSpanCm,
			const FVector& CamRight,
			const FVector& CamUp,
			const FVector& CamFwd)
		{
			TArray<float> ZBuf;
			ZBuf.Init(-FLT_MAX, PanelRes * PanelRes);
			const double InvSpan = static_cast<double>(PanelRes) / FMath::Max(2.0 * HalfSpanCm, 1.0);

			auto Raster = [&](const TArray<FVector3f>& Pos, const TArray<uint32>& Idx, const TBitArray<>& Mask, bool bGarment)
			{
				const int32 NumV = Pos.Num();
				for (int32 i = 0; i + 2 < Idx.Num(); i += 3)
				{
					const uint32 i0 = Idx[i], i1 = Idx[i + 1], i2 = Idx[i + 2];
					if (i0 >= static_cast<uint32>(NumV) || i1 >= static_cast<uint32>(NumV) || i2 >= static_cast<uint32>(NumV)) continue;
					if (!Mask[i0] && !Mask[i1] && !Mask[i2]) continue;
					const FVector P0(Pos[i0]), P1(Pos[i1]), P2(Pos[i2]);
					if (P0.ContainsNaN() || P1.ContainsNaN() || P2.ContainsNaN()) continue;

					FVector TriN = FVector::CrossProduct(P2 - P0, P1 - P0).GetSafeNormal();
					if (TriN.IsNearlyZero()) continue;
					if (FVector::DotProduct(TriN, CamFwd) < 0.0) TriN = -TriN;

					auto Proj = [&](const FVector& P, float& OX, float& OY, float& OZ)
					{
						const FVector Rel = P - ViewCenter;
						OX = static_cast<float>((FVector::DotProduct(Rel, CamRight) + HalfSpanCm) * InvSpan);
						OY = static_cast<float>((HalfSpanCm - FVector::DotProduct(Rel, CamUp)) * InvSpan);
						OZ = static_cast<float>(FVector::DotProduct(Rel, CamFwd));
					};
					float X0, Y0, Z0, X1, Y1, Z1, X2, Y2, Z2;
					Proj(P0, X0, Y0, Z0);
					Proj(P1, X1, Y1, Z1);
					Proj(P2, X2, Y2, Z2);

					const int32 MinX = FMath::Max(0, FMath::FloorToInt32(FMath::Min3(X0, X1, X2)));
					const int32 MaxX = FMath::Min(PanelRes - 1, FMath::CeilToInt32(FMath::Max3(X0, X1, X2)));
					const int32 MinY = FMath::Max(0, FMath::FloorToInt32(FMath::Min3(Y0, Y1, Y2)));
					const int32 MaxY = FMath::Min(PanelRes - 1, FMath::CeilToInt32(FMath::Max3(Y0, Y1, Y2)));
					if (MinX > MaxX || MinY > MaxY) continue;

					const float Den = (Y1 - Y2) * (X0 - X2) + (X2 - X1) * (Y0 - Y2);
					if (FMath::Abs(Den) < 1.0e-5f) continue;
					const float InvDen = 1.0f / Den;

					FColor Shade = ShadeClayNormal(TriN, -CamFwd, CamRight, CamUp);
					if (!bGarment)
					{
						Shade = FColor(
							static_cast<uint8>(FMath::Clamp(static_cast<int32>(Shade.R) * 82 / 100 + 26, 0, 255)),
							static_cast<uint8>(FMath::Clamp(static_cast<int32>(Shade.G) * 74 / 100 + 16, 0, 255)),
							static_cast<uint8>(FMath::Clamp(static_cast<int32>(Shade.B) * 70 / 100 + 14, 0, 255)),
							255);
					}
					else
					{
						Shade = FColor(
							static_cast<uint8>(FMath::Clamp(static_cast<int32>(Shade.R) * 80 / 100 + 20, 0, 255)),
							static_cast<uint8>(FMath::Clamp(static_cast<int32>(Shade.G) * 90 / 100 + 28, 0, 255)),
							static_cast<uint8>(FMath::Clamp(static_cast<int32>(Shade.B) * 98 / 100 + 34, 0, 255)),
							255);
					}

					for (int32 py = MinY; py <= MaxY; ++py)
					{
						const float FY = static_cast<float>(py) + 0.5f;
						for (int32 px = MinX; px <= MaxX; ++px)
						{
							const float FX = static_cast<float>(px) + 0.5f;
							const float W0 = ((Y1 - Y2) * (FX - X2) + (X2 - X1) * (FY - Y2)) * InvDen;
							const float W1 = ((Y2 - Y0) * (FX - X2) + (X0 - X2) * (FY - Y2)) * InvDen;
							const float W2 = 1.0f - W0 - W1;
							if (W0 < -1.0e-4f || W1 < -1.0e-4f || W2 < -1.0e-4f) continue;

							const float Z = W0 * Z0 + W1 * Z1 + W2 * Z2;
							const int32 ZIdx = py * PanelRes + px;
							if (Z > ZBuf[ZIdx])
							{
								ZBuf[ZIdx] = Z;
								Canvas[(PanelY + py) * CanvasW + (PanelX + px)] = Shade;
							}
						}
					}
				}
			};

			Raster(BodyPos, BodyIdx, BodyDrawMask, false);
			Raster(GarmentPos, GarmentIdx, GarmentDrawMask, true);

			// Draw floor reference line (cyan) and settled baseline hem reference line (emerald dashed)
			auto MapZToY = [&](double WorldZ) -> int32
			{
				const double RelUp = WorldZ - FVector::DotProduct(ViewCenter, CamUp);
				return PanelY + FMath::RoundToInt32(static_cast<float>((HalfSpanCm - RelUp) * InvSpan));
			};
			const int32 FloorY = MapZToY(DetectedFloorZ);
			if (FloorY >= PanelY + 2 && FloorY < PanelY + PanelRes - 2)
			{
				DrawLineSegment(Canvas, CanvasW, CanvasH, PanelX + 6, FloorY, PanelX + PanelRes - 6, FloorY, FColor(70, 200, 240, 255), 1);
			}
			const int32 BaseHemY = MapZToY(BaselineHemAbsZ);
			if (BaseHemY >= PanelY + 2 && BaseHemY < PanelY + PanelRes - 2)
			{
				for (int32 segX = PanelX + 8; segX + 8 < PanelX + PanelRes - 8; segX += 14)
				{
					DrawLineSegment(Canvas, CanvasW, CanvasH, segX, BaseHemY, segX + 7, BaseHemY, FColor(84, 232, 136, 255), 1);
				}
			}

			// Highlight live hem vertices (gold = healthy, red = below floor or ratcheted high)
			for (const int32 hv : HemVertices)
			{
				if (!GarmentPos.IsValidIndex(hv)) continue;
				const FVector P(GarmentPos[hv]);
				if (P.ContainsNaN()) continue;
				const FVector Rel = P - ViewCenter;
				const int32 PX = PanelX + FMath::RoundToInt32(static_cast<float>((FVector::DotProduct(Rel, CamRight) + HalfSpanCm) * InvSpan));
				const int32 PY = PanelY + FMath::RoundToInt32(static_cast<float>((HalfSpanCm - FVector::DotProduct(Rel, CamUp)) * InvSpan));
				if (PX < PanelX + 2 || PX >= PanelX + PanelRes - 2 || PY < PanelY + 2 || PY >= PanelY + PanelRes - 2) continue;
				const double Elev = FVector::DotProduct(P, CamUp);
				const bool bBad = (Elev < DetectedFloorZ - 1.5) || (Elev > BaselineHemAbsZ + 5.5);
				const FColor DotCol = bBad ? FColor(255, 68, 68, 255) : FColor(255, 215, 90, 255);
				for (int32 dy = -1; dy <= 1; ++dy)
				{
					for (int32 dx = -1; dx <= 1; ++dx)
					{
						Canvas[(PY + dy) * CanvasW + (PX + dx)] = DotCol;
					}
				}
			}
		}

		static bool ComposeStrideRatchetStripPng(
			const FString& OutputPngPath,
			int32 RequestedRes,
			const FStrideRatchetOpticsReport& Report,
			const TArray<FVector3f> SnapBodyPos[3],
			const TArray<uint32>& BodyIdx,
			const TBitArray<>& BodyDrawMask,
			const TArray<FVector3f> SnapGarmentPos[3],
			const TArray<uint32>& GarmentIdx,
			const TBitArray<>& GarmentDrawMask,
			const TArray<int32>& HemVertices,
			double BaselineHemAbsZ,
			const FVector& ViewCenter,
			double HalfSpanCm,
			const FVector& CharLeft,
			const FVector& CharUp,
			const FVector& CharFwd)
		{
			if (OutputPngPath.IsEmpty()) return false;
			const FString Dir = FPaths::GetPath(OutputPngPath);
			if (!Dir.IsEmpty()) IFileManager::Get().MakeDirectory(*Dir, true);

			const int32 PanelRes = FMath::Clamp(RequestedRes, 192, 1024);
			const int32 HeaderH = 34;
			const int32 FooterH = 66;
			const int32 CanvasW = PanelRes * 4;
			const int32 CanvasH = HeaderH + PanelRes + FooterH;
			TArray<FColor> Canvas;
			Canvas.Init(FColor(18, 21, 27, 255), CanvasW * CanvasH);

			// Oblique 35-deg front-side camera shows both sagittal stride kick & lateral bell width simultaneously!
			const FVector ObliqueFwd = (CharFwd * 0.82 + (-CharLeft) * 0.57).GetSafeNormal();
			const FVector ObliqueRight = FVector::CrossProduct(CharUp, ObliqueFwd).GetSafeNormal();

			for (int32 s = 0; s < 3; ++s)
			{
				RenderStrideSnapshotPanel(
					Canvas, CanvasW, CanvasH, s * PanelRes, HeaderH, PanelRes,
					SnapBodyPos[s], BodyIdx, BodyDrawMask,
					SnapGarmentPos[s], GarmentIdx, GarmentDrawMask,
					HemVertices, Report.DetectedFloorZCm, BaselineHemAbsZ,
					ViewCenter, HalfSpanCm, ObliqueRight, CharUp, ObliqueFwd);
			}

			// Panel 4: Multi-Stride Hem Elevation & Bell-Width Retention Trajectory Chart
			{
				const int32 PX0 = PanelRes * 3;
				const int32 PlotX0 = PX0 + 20;
				const int32 PlotX1 = PX0 + PanelRes - 16;
				const int32 PlotY0 = HeaderH + 24;
				const int32 PlotY1 = HeaderH + PanelRes - 62;
				DrawRectOutline(Canvas, CanvasW, CanvasH, PlotX0, PlotY0, PlotX1, PlotY1, FColor(68, 76, 92, 255), 1);

				if (Report.Checkpoints.Num() >= 2)
				{
					float MinZ = 0.0f, MaxZ = Report.BaselineHemMeanAboveFloorCm + 12.0f;
					float MaxT = 0.1f;
					for (const FStrideRatchetCheckpointSample& C : Report.Checkpoints)
					{
						MinZ = FMath::Min3(MinZ, C.RawHemP05AboveFloorCm - 3.0f, C.PelvisCompensatedHemMeanZCm - 3.0f);
						MaxZ = FMath::Max(MaxZ, C.PelvisCompensatedHemMeanZCm + 5.0f);
						MaxT = FMath::Max(MaxT, C.TimeSec);
					}
					const float SpanZ = FMath::Max(MaxZ - MinZ, 5.0f);
					auto MapZ = [&](float T, float ZCm, int32& OX, int32& OY)
					{
						const float U = FMath::Clamp(T / MaxT, 0.0f, 1.0f);
						const float V = FMath::Clamp((ZCm - MinZ) / SpanZ, 0.0f, 1.0f);
						OX = PlotX0 + 2 + FMath::RoundToInt32(U * static_cast<float>(PlotX1 - PlotX0 - 4));
						OY = PlotY1 - 2 - FMath::RoundToInt32(V * static_cast<float>(PlotY1 - PlotY0 - 4));
					};

					// Draw Floor Z = 0 line (cyan) & Baseline Hem Mean line (dim green)
					int32 FX0, FY0, FX1, FY1;
					MapZ(0.0f, 0.0f, FX0, FY0);
					MapZ(MaxT, 0.0f, FX1, FY1);
					DrawLineSegment(Canvas, CanvasW, CanvasH, FX0, FY0, FX1, FY1, FColor(64, 170, 210, 255), 1);

					MapZ(0.0f, Report.BaselineHemMeanAboveFloorCm, FX0, FY0);
					MapZ(MaxT, Report.BaselineHemMeanAboveFloorCm, FX1, FY1);
					DrawLineSegment(Canvas, CanvasW, CanvasH, FX0, FY0, FX1, FY1, FColor(60, 145, 92, 255), 1);

					for (int32 i = 1; i < Report.Checkpoints.Num(); ++i)
					{
						const FStrideRatchetCheckpointSample& A = Report.Checkpoints[i - 1];
						const FStrideRatchetCheckpointSample& B = Report.Checkpoints[i];
						int32 X0, Y0, X1, Y1;

						// Pelvis-compensated Hem Mean Z (gold/red)
						MapZ(A.TimeSec, A.PelvisCompensatedHemMeanZCm, X0, Y0);
						MapZ(B.TimeSec, B.PelvisCompensatedHemMeanZCm, X1, Y1);
						DrawLineSegment(Canvas, CanvasW, CanvasH, X0, Y0, X1, Y1, FColor(255, 205, 85, 255), 2);

						// Raw lowest P05 above floor (coral when < 0 floor sag, mint otherwise)
						MapZ(A.TimeSec, A.RawHemP05AboveFloorCm, X0, Y0);
						MapZ(B.TimeSec, B.RawHemP05AboveFloorCm, X1, Y1);
						const bool bSub = (A.RawHemP05AboveFloorCm < -1.0f || B.RawHemP05AboveFloorCm < -1.0f);
						DrawLineSegment(Canvas, CanvasW, CanvasH, X0, Y0, X1, Y1, bSub ? FColor(255, 75, 75, 255) : FColor(115, 235, 195, 255), 1);
					}
				}

				const FString C1 = FString::Printf(TEXT("RISE:%.1fMM SLOPE:%.1fMM/S"), Report.NetHemRatchetRiseMm, Report.HemElevationSlopeMmPerSec);
				const FString C2 = FString::Printf(TEXT("FLOOR_SAG:%.1fMM TUNNEL:%d"), Report.WorstFloorSubmergenceMm, Report.PeakLowerLegTunnelingVertexCount);
				const FString C3 = FString::Printf(TEXT("BELL:%.2fX SHIN_WRAP:%.2f"), Report.MinLateBellWidthRetentionRatio, Report.PeakShinWrapArcFraction);
				DrawBitmapText(Canvas, CanvasW, CanvasH, C1, PX0 + 10, PlotY1 + 8, FColor(255, 215, 130, 255), 1);
				DrawBitmapText(Canvas, CanvasW, CanvasH, C2, PX0 + 10, PlotY1 + 24, FColor(225, 230, 240, 255), 1);
				DrawBitmapText(Canvas, CanvasW, CanvasH, C3, PX0 + 10, PlotY1 + 40, FColor(120, 235, 255, 255), 1);
			}

			for (int32 p = 0; p < 4; ++p)
			{
				DrawRectOutline(Canvas, CanvasW, CanvasH, p * PanelRes, HeaderH, (p + 1) * PanelRes - 1, HeaderH + PanelRes - 1, FColor(58, 64, 78, 255), 1);
			}

			const int32 HdrScale = (PanelRes < 320) ? 1 : 2;
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("1: EARLY STRIDE"), 10, 10, FColor(240, 244, 250, 255), HdrScale);
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("2: MID WALK"), PanelRes + 10, 10, FColor(240, 244, 250, 255), HdrScale);
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("3: LATE WALK"), PanelRes * 2 + 10, 10, FColor(255, 215, 130, 255), HdrScale);
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("4: RATCHET CURVE"), PanelRes * 3 + 10, 10, FColor(120, 235, 255, 255), HdrScale);

			const FColor StatusCol = Report.bPassed ? FColor(84, 232, 136, 255) : FColor(255, 96, 96, 255);
			const FString Line1 = FString::Printf(
				TEXT("STRIDE_RATCHET %s (%s) RISE=%.1fMM(%.1fMM/S) FLOOR_SAG=%.1fMM"),
				Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
				*Report.FailureCode,
				Report.NetHemRatchetRiseMm,
				Report.HemElevationSlopeMmPerSec,
				Report.WorstFloorSubmergenceMm);
			const FString Line2 = FString::Printf(
				TEXT("BELL_RET=%.2f SHIN_WRAP=%.2f TUNNEL=%d STEPS=%d LIVE_CLOTH=%d"),
				Report.MinLateBellWidthRetentionRatio,
				Report.PeakShinWrapArcFraction,
				Report.PeakLowerLegTunnelingVertexCount,
				Report.TotalSimulatedSubsteps,
				Report.bSteppedLiveClothSimulation ? 1 : 0);
			const int32 S1 = (Line1.Len() * 12 + 28 <= CanvasW) ? 2 : 1;
			const int32 S2 = (Line2.Len() * 12 + 28 <= CanvasW) ? 2 : 1;
			const int32 FooterScale = FMath::Min(S1, S2);
			DrawBitmapText(Canvas, CanvasW, CanvasH, Line1, 14, HeaderH + PanelRes + 12, StatusCol, FooterScale);
			DrawBitmapText(Canvas, CanvasW, CanvasH, Line2, 14, HeaderH + PanelRes + 38, FColor(210, 218, 230, 255), FooterScale);

			return SaveColorBufferToPng(OutputPngPath, CanvasW, CanvasH, Canvas);
		}
	}

	FStrideRatchetOpticsReport RunMultiStrideGarmentRatchetOptics(
		UObject* BodyMeshOrComponent,
		UObject* GarmentMeshOrComponent,
		UAnimSequenceBase* LocomotionAnimation,
		const FStrideRatchetOpticsConfig& Config)
	{
		using namespace StrideRatchetInternal;

		FStrideRatchetOpticsReport Report;

		auto FinalizeJsonAndReturn = [&](bool bBuildJson) -> FStrideRatchetOpticsReport&
		{
			if (bBuildJson)
			{
				TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
				Root->SetBoolField(TEXT("passed"), Report.bPassed);
				Root->SetBoolField(TEXT("used_hardware_rhi"), Report.bUsedHardwareRhi);
				Root->SetBoolField(TEXT("stepped_live_cloth_simulation"), Report.bSteppedLiveClothSimulation);
				Root->SetBoolField(TEXT("used_gpu_vram_checkpoints"), Report.bUsedGpuVramCheckpoints);
				Root->SetBoolField(TEXT("used_pie_hitch_profile"), Report.bUsedPieHitchProfile);
				AddPlayStepStatsToJson(*Root, Report.Play);
				Root->SetBoolField(TEXT("detected_bifurcated_trousers"), Report.bDetectedBifurcatedTrousers);
				Root->SetStringField(TEXT("body_target"), Report.BodyTargetName);
				Root->SetStringField(TEXT("garment_target"), Report.GarmentTargetName);
				Root->SetStringField(TEXT("animation_name"), Report.AnimationName);
				Root->SetStringField(TEXT("failure_code"), Report.FailureCode);
				TArray<TSharedPtr<FJsonValue>> CodesArr;
				for (const FString& C : Report.FailureCodes) CodesArr.Add(MakeShared<FJsonValueString>(C));
				Root->SetArrayField(TEXT("failure_codes"), CodesArr);
				Root->SetNumberField(TEXT("evaluated_checkpoint_count"), Report.EvaluatedCheckpointCount);
				Root->SetNumberField(TEXT("total_simulated_substeps"), Report.TotalSimulatedSubsteps);
				Root->SetNumberField(TEXT("detected_floor_z_cm"), Report.DetectedFloorZCm);
				Root->SetNumberField(TEXT("baseline_hem_mean_above_floor_cm"), Report.BaselineHemMeanAboveFloorCm);
				Root->SetNumberField(TEXT("baseline_hem_lateral_width_cm"), Report.BaselineHemLateralWidthCm);
				Root->SetNumberField(TEXT("net_hem_ratchet_rise_mm"), Report.NetHemRatchetRiseMm);
				Root->SetNumberField(TEXT("anterior_sector_net_hem_rise_mm"), Report.AnteriorSectorNetHemRiseMm);
				Root->SetNumberField(TEXT("hem_elevation_slope_mm_per_sec"), Report.HemElevationSlopeMmPerSec);
				Root->SetNumberField(TEXT("worst_floor_submergence_mm"), Report.WorstFloorSubmergenceMm);
				Root->SetNumberField(TEXT("min_late_bell_width_retention_ratio"), Report.MinLateBellWidthRetentionRatio);
				Root->SetNumberField(TEXT("peak_shin_wrap_arc_fraction"), Report.PeakShinWrapArcFraction);
				Root->SetNumberField(TEXT("peak_lower_leg_tunneling_vertex_count"), Report.PeakLowerLegTunnelingVertexCount);
				Root->SetNumberField(TEXT("measured_hem_circumference_cm"), Report.MeasuredHemCircumferenceCm);
				Root->SetNumberField(TEXT("peak_knee_stride_sep_cm"), Report.PeakKneeStrideSepCm);
				Root->SetNumberField(TEXT("peak_ankle_stride_sep_cm"), Report.PeakAnkleStrideSepCm);
				Root->SetNumberField(TEXT("hem_girth_to_stride_envelope_ratio"), Report.HemGirthToStrideEnvelopeRatio);
				Root->SetNumberField(TEXT("peak_walk_waist_pouch_bulge_mm"), Report.PeakWalkWaistPouchBulgeMm);
				TArray<TSharedPtr<FJsonValue>> OffArr;
				for (const FOpticsVertexOffender& Off : Report.TopOffenders)
				{
					TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
					O->SetNumberField(TEXT("vertex_index"), Off.VertexIndex);
					O->SetNumberField(TEXT("frame_index"), Off.FrameIndex);
					O->SetStringField(TEXT("issue_type"), Off.IssueType);
					O->SetStringField(TEXT("region"), Off.RegionName);
					O->SetNumberField(TEXT("severity_mm"), Off.SeverityMm);
					O->SetNumberField(TEXT("x_cm"), Off.LocationCm.X);
					O->SetNumberField(TEXT("y_cm"), Off.LocationCm.Y);
					O->SetNumberField(TEXT("z_cm"), Off.LocationCm.Z);
					O->SetStringField(TEXT("detail"), Off.Detail);
					OffArr.Add(MakeShared<FJsonValueObject>(O));
				}
				Root->SetArrayField(TEXT("top_offenders"), OffArr);
				Root->SetStringField(TEXT("diagnostic_strip_png_path"), Report.DiagnosticStripPngPath);

				FString OutStr;
				TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&OutStr);
				FJsonSerializer::Serialize(Root, Writer);
				Report.SummaryJson = MoveTemp(OutStr);
			}
			return Report;
		};

		auto FailWith = [&](const TCHAR* Code, const FString& Msg) -> FStrideRatchetOpticsReport
		{
			Report.bPassed = false;
			Report.FailureCode = Code;
			Report.FailureCodes.AddUnique(Code);
			Report.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — StrideRatchet] FAIL (%s): %s"), Code, *Msg);
			FinalizeJsonAndReturn(true);
			return Report;
		};

		if (!IsValid(BodyMeshOrComponent) || !IsValid(GarmentMeshOrComponent) || !IsValid(LocomotionAnimation) ||
			BodyMeshOrComponent->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject) || BodyMeshOrComponent->IsTemplate() ||
			GarmentMeshOrComponent->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject) || GarmentMeshOrComponent->IsTemplate() ||
			LocomotionAnimation->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject) || LocomotionAnimation->IsTemplate())
		{
			return FailWith(TEXT("STRIDE_RATCHET_INVALID_INPUT"), TEXT("Null, CDO, or template body, garment, or locomotion animation."));
		}

		if (LocomotionAnimation->IsA<UAnimMontage>() || LocomotionAnimation->IsValidAdditive() || LocomotionAnimation->GetPlayLength() <= 0.01f)
		{
			return FailWith(TEXT("STRIDE_RATCHET_INVALID_INPUT"),
				FString::Printf(TEXT("LocomotionAnimation '%s' must be a non-additive UAnimSequenceBase (not a montage) with PlayLength > 0.01s."),
					*LocomotionAnimation->GetName()));
		}

		USkinnedMeshComponent* BodySkinned = Cast<USkinnedMeshComponent>(BodyMeshOrComponent);
		USkeletalMeshComponent* BodySkel = Cast<USkeletalMeshComponent>(BodyMeshOrComponent);
		if (!BodySkel && BodySkinned && BodySkinned->LeaderPoseComponent.IsValid())
		{
			BodySkel = Cast<USkeletalMeshComponent>(BodySkinned->LeaderPoseComponent.Get());
		}
		const USkeletalMesh* BodyMesh = BodySkinned
			? Cast<USkeletalMesh>(BodySkinned->GetSkinnedAsset())
			: Cast<USkeletalMesh>(BodyMeshOrComponent);

		USkinnedMeshComponent* GarmentSkinned = Cast<USkinnedMeshComponent>(GarmentMeshOrComponent);
		USkeletalMeshComponent* GarmentSkel = Cast<USkeletalMeshComponent>(GarmentMeshOrComponent);
		const USkinnedAsset* GarmentMesh = GarmentSkinned
			? GarmentSkinned->GetSkinnedAsset()
			: Cast<USkinnedAsset>(GarmentMeshOrComponent);
		const USkeletalMesh* GarmentAsSkelMesh = Cast<USkeletalMesh>(GarmentMesh);
		const bool bGarmentIsChaosClothComp = (GarmentSkinned != nullptr && GarmentSkel == nullptr && IsChaosClothComponent(GarmentSkinned));

		if (!IsValid(BodyMesh) || !IsValid(GarmentMesh) || BodyMesh->IsCompiling() || GarmentMesh->IsCompiling())
		{
			return FailWith(TEXT("STRIDE_RATCHET_INVALID_INPUT"), TEXT("Body must resolve to a compiled USkeletalMesh and Garment to a compiled USkeletalMesh or USkinnedAsset (UChaosClothAsset)."));
		}

		Report.BodyTargetName = BodySkinned ? BodySkinned->GetName() : BodyMesh->GetName();
		Report.GarmentTargetName = GarmentSkinned ? GarmentSkinned->GetName() : GarmentMesh->GetName();
		Report.AnimationName = LocomotionAnimation->GetName();

		// Verify animation skeleton compatibility against external IKRetarget driver (when live-stepping) or BodyMesh
		const FReferenceSkeleton& BodyRefSkel = BodyMesh->GetRefSkeleton();
		UWorld* PreLiveWorld = GarmentSkinned ? GarmentSkinned->GetWorld() : (BodySkel ? BodySkel->GetWorld() : nullptr);
		USkeletalMeshComponent* PreAnimDriver = (IsValid(BodySkel) && IsValid(GarmentSkinned) && IsValid(PreLiveWorld))
			? ResolveExternalAnimationDriverComponent(BodySkel, Config.OptionalAnimationDriverComponent)
			: nullptr;
		const USkeletalMesh* AnimCompatMesh = (IsValid(PreAnimDriver) && PreAnimDriver != BodySkel && PreAnimDriver->GetSkeletalMeshAsset())
			? PreAnimDriver->GetSkeletalMeshAsset()
			: BodyMesh;
		const FReferenceSkeleton& AnimCompatRefSkel = AnimCompatMesh->GetRefSkeleton();
		if (const USkeleton* AnimSkel = LocomotionAnimation->GetSkeleton())
		{
			const FReferenceSkeleton& AnimRef = AnimSkel->GetReferenceSkeleton();
			int32 SharedBones = 0;
			for (int32 b = 0; b < AnimRef.GetNum(); ++b)
			{
				if (AnimCompatRefSkel.FindBoneIndex(AnimRef.GetBoneName(b)) != INDEX_NONE)
				{
					++SharedBones;
				}
			}
			if (SharedBones < 2)
			{
				return FailWith(TEXT("STRIDE_RATCHET_INVALID_INPUT"),
					FString::Printf(TEXT("Animation '%s' skeleton shares < 2 bones with '%s'."), *Report.AnimationName, *AnimCompatMesh->GetName()));
			}
		}

		FRawSkinnedSurface RawBodySurf;
		FRawSkinnedSurface RawGarmentSurf;
		if (!ExtractRawSkinnedSurface(BodyMesh, Config.ActiveLOD, RawBodySurf) ||
			!ExtractRawSkinnedSurface(GarmentMesh, Config.ActiveLOD, RawGarmentSurf))
		{
			return FailWith(TEXT("STRIDE_RATCHET_UNREADABLE_GEOMETRY"), TEXT("Unable to read vertex/triangle buffers from Body or Garment mesh."));
		}

		const bool bSameSingleMesh = (BodyMesh == GarmentMesh && BodySkinned == GarmentSkinned);
		TBitArray<> BodySkinMask = RawBodySurf.ValidMask;
		TBitArray<> OuterGarmentMask = RawGarmentSurf.ValidMask;
		if (bSameSingleMesh)
		{
			bool bAnyClothVert = false;
			for (int32 v = 0; v < RawGarmentSurf.RestPos.Num(); ++v)
			{
				if (RawGarmentSurf.ValidMask[v] && RawGarmentSurf.IsClothSectionVert[v])
				{
					bAnyClothVert = true;
					BodySkinMask[v] = false;
				}
				else
				{
					OuterGarmentMask[v] = false;
				}
			}
			if (!bAnyClothVert)
			{
				return FailWith(TEXT("STRIDE_RATCHET_INVALID_INPUT"), TEXT("Body and Garment refer to the same mesh with zero cloth sections."));
			}
		}

		const FTransform BodyToGarment = (BodySkinned && GarmentSkinned)
			? BodySkinned->GetComponentTransform().GetRelativeTransform(GarmentSkinned->GetComponentTransform())
			: FTransform::Identity;

		TArray<FTransform> BodyRefCS;
		BuildRefBoneCS(BodyRefSkel, BodyRefCS);
		FSkelLandmarks LM;
		ResolveLandmarks(BodyRefSkel, BodyRefCS, LM);
		const FVector CharUp = BodyToGarment.TransformVectorNoScale(LM.CharUp).GetSafeNormal();
		const FVector CharLeft = BodyToGarment.TransformVectorNoScale(LM.CharLeft).GetSafeNormal();
		const FVector CharFwd = BodyToGarment.TransformVectorNoScale(LM.CharFwd).GetSafeNormal();

		TBitArray<> GarmentInnerWall;
		MarkInnerDoubleWallVertices(RawGarmentSurf.RestPos, RawGarmentSurf.RestNormals, OuterGarmentMask, CharUp, GarmentInnerWall);
		for (int32 v = 0; v < OuterGarmentMask.Num(); ++v)
		{
			if (GarmentInnerWall[v]) OuterGarmentMask[v] = false;
		}

		// Identify non-arm outer garment bounds & tracked lower-hem vertices in rest pose
		const FReferenceSkeleton& GarmentRefSkel = GarmentMesh->GetRefSkeleton();
		TBitArray<> IsArmGarmentVert(false, RawGarmentSurf.RestPos.Num());
		double GarmentMinZ = DBL_MAX, GarmentMaxZ = -DBL_MAX;
		for (int32 v = 0; v < RawGarmentSurf.RestPos.Num(); ++v)
		{
			if (!OuterGarmentMask[v] || RawGarmentSurf.RestPos[v].ContainsNaN()) continue;
			const int32 DomB = RawGarmentSurf.DominantBoneIdx[v];
			if (GarmentRefSkel.IsValidIndex(DomB))
			{
				const FString BLow = GarmentRefSkel.GetBoneName(DomB).ToString().ToLower();
				if (IsArmOrHeadBoneName(BLow))
				{
					IsArmGarmentVert[v] = true;
					continue;
				}
			}
			const double Z = FVector::DotProduct(FVector(RawGarmentSurf.RestPos[v]), CharUp);
			GarmentMinZ = FMath::Min(GarmentMinZ, Z);
			GarmentMaxZ = FMath::Max(GarmentMaxZ, Z);
		}
		if (GarmentMinZ >= GarmentMaxZ - 1.0)
		{
			return FailWith(TEXT("STRIDE_RATCHET_UNREADABLE_GEOMETRY"), TEXT("Garment contains insufficient non-arm lower/torso vertices."));
		}

		Report.bDetectedBifurcatedTrousers = DetectBifurcatedTrouserTubes(
			RawGarmentSurf.RestPos, RawGarmentSurf.Indices, OuterGarmentMask, CharUp, CharLeft, GarmentMinZ, GarmentMaxZ);

		const double HemBandTopZ = GarmentMinZ + FMath::Clamp((GarmentMaxZ - GarmentMinZ) * 0.06, 2.0, 6.0);
		TArray<int32> HemVertices;
		for (int32 v = 0; v < RawGarmentSurf.RestPos.Num(); ++v)
		{
			if (!OuterGarmentMask[v] || IsArmGarmentVert[v] || RawGarmentSurf.RestPos[v].ContainsNaN()) continue;
			const double Z = FVector::DotProduct(FVector(RawGarmentSurf.RestPos[v]), CharUp);
			if (Z <= HemBandTopZ)
			{
				HemVertices.Add(v);
			}
		}
		if (HemVertices.Num() < 6)
		{
			return FailWith(TEXT("STRIDE_RATCHET_UNREADABLE_GEOMETRY"), TEXT("Could not isolate >= 6 lower hem vertices on Garment."));
		}

		// Classify lower-leg & dorsal-foot body vertices for shin-wrap radius & hem tunneling checks
		TArray<int32> LowerLegAndFootBodyVerts;
		TBitArray<> BodyVertIsFoot(false, RawBodySurf.RestPos.Num());
		for (int32 v = 0; v < RawBodySurf.RestPos.Num(); ++v)
		{
			if (!BodySkinMask[v] || RawBodySurf.RestPos[v].ContainsNaN()) continue;
			const int32 DomB = RawBodySurf.DominantBoneIdx[v];
			if (!BodyRefSkel.IsValidIndex(DomB)) continue;
			const FString Low = BodyRefSkel.GetBoneName(DomB).ToString().ToLower();
			bool bFoot = false;
			if (IsLowerLegOrFootBoneName(Low, bFoot))
			{
				LowerLegAndFootBodyVerts.Add(v);
				BodyVertIsFoot[v] = bFoot;
			}
		}

		const int32 NumCheckpoints = FMath::Clamp(Config.CheckpointCount, 4, 24);
		const float ClipLen = FMath::Max(LocomotionAnimation->GetPlayLength(), 0.02f);
		const float SafeRateScale = GetSafeAnimRateScale(LocomotionAnimation);
		const float EffectiveCycleWallSec = ClipLen / SafeRateScale;
		const bool bPieHitchMode = Config.bEnablePieHitchStressProfile;
		// In a running Play world, step the whole game and leave its own settings for the garment alone.
		FScopedPlayStepper PlayStepper;
		const bool bPlay = Config.bStepRealPlay && IsValid(BodySkel) && IsValid(GarmentSkinned) &&
			PlayStepper.Begin(GarmentSkinned->GetWorld(), BodySkel, GarmentSkinned);
		Report.bUsedPieHitchProfile = bPieHitchMode;
		const float SafeHz = bPieHitchMode
			? FMath::Clamp(Config.TargetPieFps, 15.0f, 120.0f)
			: (bPlay ? FMath::Clamp(Config.PlayFps, 15.0f, 240.0f) : FMath::Clamp(Config.SubstepHz, 20.0f, 240.0f));
		const float SubDt = 1.0f / SafeHz;
		const float RequestedWalkDur = (Config.TotalWalkDurationSec <= 0.0f)
			? FMath::Clamp(EffectiveCycleWallSec * 3.0f, 4.80f, 16.0f)
			: Config.TotalWalkDurationSec;
		const float SafeWalkDur = FMath::Clamp(RequestedWalkDur, 0.40f, 30.0f);
		const float SafeWarmupDur = FMath::Clamp(Config.InitialSettleSec, 0.0f, 2.5f);

		if (!GUsingNullRHI && GDynamicRHI != nullptr && FApp::CanEverRender() &&
			GarmentSkinned != nullptr && GarmentSkinned->GetWorld() != nullptr && GarmentSkinned->IsRegistered())
		{
			Report.bUsedHardwareRhi = true;
		}

		TArray<FVector3f> SnapBodyPos[3];
		TArray<FVector3f> SnapGarmentPos[3];
		bool bCapturedSnap[3] = { false, false, false };

		double BasePelvisZ = 0.0;
		double BaselineHemAbsZ = GarmentMinZ;
		bool bBaselineClosedSkirtTube = false;
		float PeakHemHeightStrideSepCm = 0.0f;

		auto RecordCheckpoint = [&](
			int32 CheckpointIdx,
			float WalkTimeSec,
			const TArray<FTransform>& LiveBodyCS,
			const TArray<FVector3f>& LiveBodyPos,
			const TArray<FVector3f>& LiveBodyNorm,
			const TArray<FVector3f>& LiveGarmentPos)
		{
			auto TransformBodyBonePt = [&](int32 BoneIdx) -> FVector
			{
				if (BoneIdx == INDEX_NONE || !LiveBodyCS.IsValidIndex(BoneIdx)) return FVector::ZeroVector;
				return BodyToGarment.TransformPosition(LiveBodyCS[BoneIdx].GetTranslation());
			};

			if (CheckpointIdx == 0)
			{
				// Auto-detect floor plane from lowest body/foot vertex or foot/ball bone at t = 0
				double LowestZ = DBL_MAX;
				for (int32 v = 0; v < LiveBodyPos.Num(); ++v)
				{
					if (!BodySkinMask[v] || LiveBodyPos[v].ContainsNaN()) continue;
					LowestZ = FMath::Min(LowestZ, FVector::DotProduct(FVector(LiveBodyPos[v]), CharUp));
				}
				if (LowestZ >= 1.0e20)
				{
					if (LM.FootL != INDEX_NONE) LowestZ = FMath::Min(LowestZ, FVector::DotProduct(TransformBodyBonePt(LM.FootL), CharUp));
					if (LM.FootR != INDEX_NONE) LowestZ = FMath::Min(LowestZ, FVector::DotProduct(TransformBodyBonePt(LM.FootR), CharUp));
				}
				if (LowestZ >= 1.0e20) LowestZ = 0.0;
				Report.DetectedFloorZCm = static_cast<float>(LowestZ + static_cast<double>(Config.FloorElevationOffsetCm));
				BasePelvisZ = (LM.PelvisIdx != INDEX_NONE)
					? FVector::DotProduct(TransformBodyBonePt(LM.PelvisIdx), CharUp)
					: Report.DetectedFloorZCm + 95.0;
			}

			const double LivePelvisZ = (LM.PelvisIdx != INDEX_NONE)
				? FVector::DotProduct(TransformBodyBonePt(LM.PelvisIdx), CharUp)
				: BasePelvisZ;
			const double PelvisBobDeltaCm = LivePelvisZ - BasePelvisZ;

			TArray<float> HemAboveFloor;
			TArray<float> AnteriorHemAboveFloor;
			TArray<float> HemLats;
			HemAboveFloor.Reserve(HemVertices.Num());
			AnteriorHemAboveFloor.Reserve(HemVertices.Num());
			HemLats.Reserve(HemVertices.Num());
			double SumHemAboveFloor = 0.0;
			double SumAnteriorHemAboveFloor = 0.0;
			const FVector PelvisPtAtSample = (LM.PelvisIdx != INDEX_NONE) ? TransformBodyBonePt(LM.PelvisIdx) : FVector::ZeroVector;

			for (const int32 hv : HemVertices)
			{
				if (!LiveGarmentPos.IsValidIndex(hv) || LiveGarmentPos[hv].ContainsNaN()) continue;
				const FVector P(LiveGarmentPos[hv]);
				const float AboveFloor = static_cast<float>(FVector::DotProduct(P, CharUp) - static_cast<double>(Report.DetectedFloorZCm));
				HemAboveFloor.Add(AboveFloor);
				SumHemAboveFloor += static_cast<double>(AboveFloor);
				HemLats.Add(static_cast<float>(FVector::DotProduct(P, CharLeft)));
				if (FVector::DotProduct(P - PelvisPtAtSample, CharFwd) > 1.0)
				{
					AnteriorHemAboveFloor.Add(AboveFloor);
					SumAnteriorHemAboveFloor += static_cast<double>(AboveFloor);
				}
			}
			if (HemAboveFloor.Num() == 0) return;
			HemAboveFloor.Sort();
			HemLats.Sort();

			const float MeanAboveFloorCm = static_cast<float>(SumHemAboveFloor / static_cast<double>(HemAboveFloor.Num()));
			const float AnteriorMeanAboveFloorCm = (AnteriorHemAboveFloor.Num() >= 3)
				? static_cast<float>(SumAnteriorHemAboveFloor / static_cast<double>(AnteriorHemAboveFloor.Num()))
				: MeanAboveFloorCm;
			const float RawP05AboveFloorCm = PercentileSorted(HemAboveFloor, 0.05f);
			const float rawP10AboveFloorCm = PercentileSorted(HemAboveFloor, 0.10f);
			const float LatWidthCm = FMath::Max(0.1f, PercentileSorted(HemLats, 0.95f) - PercentileSorted(HemLats, 0.05f));

			// Track peak knee, ankle, AND interpolated hem-elevation stride separation across checkpoints for hem girth check
			if (LM.CalfL != INDEX_NONE && LM.CalfR != INDEX_NONE)
			{
				const float KneeSep = static_cast<float>(FVector::Distance(TransformBodyBonePt(LM.CalfL), TransformBodyBonePt(LM.CalfR)));
				Report.PeakKneeStrideSepCm = FMath::Max(Report.PeakKneeStrideSepCm, KneeSep);
			}
			if (LM.FootL != INDEX_NONE && LM.FootR != INDEX_NONE)
			{
				const float AnkleSep = static_cast<float>(FVector::Distance(TransformBodyBonePt(LM.FootL), TransformBodyBonePt(LM.FootR)));
				Report.PeakAnkleStrideSepCm = FMath::Max(Report.PeakAnkleStrideSepCm, AnkleSep);
			}
			if (CheckpointIdx > 0 && LM.ThighL != INDEX_NONE && LM.ThighR != INDEX_NONE && LM.CalfL != INDEX_NONE && LM.CalfR != INDEX_NONE)
			{
				auto SampleLegAtZ = [&](int32 HipIdx, int32 KneeIdx, int32 FootIdx, double TargetZ, FVector& OutPt) -> bool
				{
					const FVector PHip = TransformBodyBonePt(HipIdx);
					const FVector PKnee = TransformBodyBonePt(KneeIdx);
					const double ZHip = FVector::DotProduct(PHip, CharUp);
					const double ZKnee = FVector::DotProduct(PKnee, CharUp);
					if (TargetZ <= ZHip && TargetZ >= ZKnee && FMath::Abs(ZHip - ZKnee) > 1.0)
					{
						const double T = FMath::Clamp((ZHip - TargetZ) / (ZHip - ZKnee), 0.0, 1.0);
						OutPt = FMath::Lerp(PHip, PKnee, T);
						return true;
					}
					if (FootIdx != INDEX_NONE)
					{
						const FVector PFoot = TransformBodyBonePt(FootIdx);
						const double ZFoot = FVector::DotProduct(PFoot, CharUp);
						if (TargetZ <= ZKnee && FMath::Abs(ZKnee - ZFoot) > 1.0)
						{
							const double T = FMath::Clamp((ZKnee - TargetZ) / (ZKnee - ZFoot), 0.0, 1.0);
							OutPt = FMath::Lerp(PKnee, PFoot, T);
							return true;
						}
					}
					return false;
				};
				FVector LeftAtHem = FVector::ZeroVector, RightAtHem = FVector::ZeroVector;
				if (SampleLegAtZ(LM.ThighL, LM.CalfL, LM.FootL, BaselineHemAbsZ, LeftAtHem) &&
					SampleLegAtZ(LM.ThighR, LM.CalfR, LM.FootR, BaselineHemAbsZ, RightAtHem))
				{
					PeakHemHeightStrideSepCm = FMath::Max(PeakHemHeightStrideSepCm, static_cast<float>(FVector::Distance(LeftAtHem, RightAtHem)));
				}
			}

			if (CheckpointIdx == 0)
			{
				Report.BaselineHemMeanAboveFloorCm = MeanAboveFloorCm;
				Report.BaselineHemLateralWidthCm = LatWidthCm;
				BaselineHemAbsZ = static_cast<double>(Report.DetectedFloorZCm) + static_cast<double>(MeanAboveFloorCm);

				// Measure pose-invariant closed-skirt hem loop circumference from the rest-pose garment mesh
				// (immune to frame-0 stride pose or gravity collapse, avoiding 30+ cm swings on the identical mesh!).
				if (!Report.bDetectedBifurcatedTrousers)
				{
					FVector RestHemCenter = FVector::ZeroVector;
					int32 RestHemCnt = 0;
					for (const int32 hv : HemVertices)
					{
						if (RawGarmentSurf.RestPos.IsValidIndex(hv) && !RawGarmentSurf.RestPos[hv].ContainsNaN())
						{
							RestHemCenter += FVector(RawGarmentSurf.RestPos[hv]);
							++RestHemCnt;
						}
					}
					if (RestHemCnt >= 12)
					{
						RestHemCenter /= static_cast<double>(RestHemCnt);
						FVector2D HemMean2D[24];
						int32 HemSecCnt[24] = {};
						for (int32 s = 0; s < 24; ++s) HemMean2D[s] = FVector2D::ZeroVector;
						for (const int32 hv : HemVertices)
						{
							if (!RawGarmentSurf.RestPos.IsValidIndex(hv) || RawGarmentSurf.RestPos[hv].ContainsNaN()) continue;
							const FVector RelH = FVector(RawGarmentSurf.RestPos[hv]) - RestHemCenter;
							const double HL = FVector::DotProduct(RelH, CharLeft);
							const double HF = FVector::DotProduct(RelH, CharFwd);
							const double Ang = FMath::Atan2(HF, HL) + PI;
							const int32 Sec = FMath::Clamp(FMath::FloorToInt32(static_cast<float>(Ang / (2.0 * PI) * 24.0)), 0, 23);
							HemMean2D[Sec] += FVector2D(HL, HF);
							++HemSecCnt[Sec];
						}
						TArray<FVector2D> OrderedLoop;
						for (int32 s = 0; s < 24; ++s)
						{
							if (HemSecCnt[s] > 0)
							{
								OrderedLoop.Add(HemMean2D[s] / static_cast<double>(HemSecCnt[s]));
							}
						}
						if (OrderedLoop.Num() >= 12)
						{
							double PerimCm = 0.0;
							for (int32 i = 0; i < OrderedLoop.Num(); ++i)
							{
								PerimCm += FVector2D::Distance(OrderedLoop[i], OrderedLoop[(i + 1) % OrderedLoop.Num()]);
							}
							Report.MeasuredHemCircumferenceCm = static_cast<float>(PerimCm);
						}
					}
				}

				// Check if baseline garment forms a closed 360-deg skirt tube around the legs (vs open-front coat/cape)
				if (!Report.bDetectedBifurcatedTrousers)
				{
					const FVector MidCenter = (LM.PelvisIdx != INDEX_NONE) ? TransformBodyBonePt(LM.PelvisIdx) : FVector::ZeroVector;
					uint32 SectorBits = 0;
					const double TestMinZ = BaselineHemAbsZ + 2.0;
					const double TestMaxZ = BaselineHemAbsZ + FMath::Max(14.0, (GarmentMaxZ - GarmentMinZ) * 0.35);
					for (int32 gv = 0; gv < LiveGarmentPos.Num(); ++gv)
					{
						if (!OuterGarmentMask[gv] || IsArmGarmentVert[gv] || LiveGarmentPos[gv].ContainsNaN()) continue;
						const FVector GP(LiveGarmentPos[gv]);
						const double GZ = FVector::DotProduct(GP, CharUp);
						if (GZ < TestMinZ || GZ > TestMaxZ) continue;
						const double GL = FVector::DotProduct(GP - MidCenter, CharLeft);
						const double GF = FVector::DotProduct(GP - MidCenter, CharFwd);
						const double Ang = FMath::Atan2(GF, GL) + PI;
						const int32 Sec = FMath::Clamp(FMath::FloorToInt32(static_cast<float>(Ang / (2.0 * PI) * 12.0)), 0, 11);
						SectorBits |= (1u << Sec);
					}
					int32 PopSectors = 0;
					for (int32 s = 0; s < 12; ++s) if (SectorBits & (1u << s)) ++PopSectors;
					bBaselineClosedSkirtTube = (PopSectors >= 11);
				}
			}

			// Evaluate per-height-slice 12-sector azimuthal shin wrap around left & right lower legs
			// (evaluates 3 thin calf slices independently and assigns each cloth vertex strictly to its nearest leg
			// so two adjacent legs standing normally never union-saturate to 9/12..12/12!).
			float CheckpointPeakShinWrap = 0.0f;
			const int32 CalfIndices[2] = { LM.CalfL, LM.CalfR };
			const int32 FootIndices[2] = { LM.FootL, LM.FootR };
			const bool bHasBothShins = (LM.CalfL != INDEX_NONE && LM.FootL != INDEX_NONE && LM.CalfR != INDEX_NONE && LM.FootR != INDEX_NONE);
			FVector ShinKnee[2] = { FVector::ZeroVector, FVector::ZeroVector };
			FVector ShinAnkle[2] = { FVector::ZeroVector, FVector::ZeroVector };
			FVector ShinDirArr[2] = { -CharUp, -CharUp };
			double ShinLenArr[2] = { 0.0, 0.0 };
			for (int32 s = 0; s < 2; ++s)
			{
				if (CalfIndices[s] != INDEX_NONE && FootIndices[s] != INDEX_NONE)
				{
					ShinKnee[s] = TransformBodyBonePt(CalfIndices[s]);
					ShinAnkle[s] = TransformBodyBonePt(FootIndices[s]);
					const FVector SV = ShinAnkle[s] - ShinKnee[s];
					ShinLenArr[s] = SV.Size();
					if (ShinLenArr[s] >= 6.0) ShinDirArr[s] = SV / ShinLenArr[s];
				}
			}
			for (int32 side = 0; side < 2; ++side)
			{
				if (ShinLenArr[side] < 6.0) continue;
				const FVector& KneeP = ShinKnee[side];
				const FVector& AnkleP = ShinAnkle[side];
				const FVector& ShinDir = ShinDirArr[side];
				const double ShinLen = ShinLenArr[side];
				const int32 OtherSide = 1 - side;
				const FVector ShinMid = 0.5 * (KneeP + AnkleP);
				const double ShinMidAboveFloor = FVector::DotProduct(ShinMid, CharUp) - static_cast<double>(Report.DetectedFloorZCm);

				// Only audit shin wrap if the baseline garment actually hangs down into shin range!
				if (static_cast<double>(Report.BaselineHemMeanAboveFloorCm) > ShinMidAboveFloor + 6.0) continue;

				TArray<float> SkinRads;
				for (const int32 bv : LowerLegAndFootBodyVerts)
				{
					if (BodyVertIsFoot[bv] || !LiveBodyPos.IsValidIndex(bv)) continue;
					const FVector BP(LiveBodyPos[bv]);
					const double T = FVector::DotProduct(BP - KneeP, ShinDir) / ShinLen;
					if (T < 0.25 || T > 0.75) continue;
					const FVector Perp = (BP - KneeP) - ShinDir * (T * ShinLen);
					const double R = Perp.Size();
					if (R > 1.5 && R < 10.5) SkinRads.Add(static_cast<float>(R));
				}
				SkinRads.Sort();
				const double EstShinRadCm = (SkinRads.Num() >= 4) ? static_cast<double>(PercentileSorted(SkinRads, 0.70f)) : 4.5;
				const double WrapDistLimitCm = EstShinRadCm + 1.25; // within 12.5 mm of shin skin

				FVector BasisA = FVector::CrossProduct(ShinDir, CharFwd).GetSafeNormal();
				if (BasisA.IsNearlyZero()) BasisA = CharLeft;
				const FVector BasisB = FVector::CrossProduct(ShinDir, BasisA).GetSafeNormal();

				uint32 SliceWrappedBits[3] = { 0u, 0u, 0u };
				for (int32 gv = 0; gv < LiveGarmentPos.Num(); ++gv)
				{
					if (!OuterGarmentMask[gv] || IsArmGarmentVert[gv] || LiveGarmentPos[gv].ContainsNaN()) continue;
					const FVector GP(LiveGarmentPos[gv]);
					const double T = FVector::DotProduct(GP - KneeP, ShinDir) / ShinLen;
					if (T < 0.25 || T >= 0.75) continue;
					const FVector Perp = (GP - KneeP) - ShinDir * (T * ShinLen);
					const double R2 = Perp.SizeSquared();
					if (R2 > WrapDistLimitCm * WrapDistLimitCm) continue;
					// Ensure this garment vertex belongs strictly to THIS leg's side rather than the adjacent opposite leg
					if (bHasBothShins && ShinLenArr[OtherSide] >= 6.0)
					{
						const double TOth = FMath::Clamp(FVector::DotProduct(GP - ShinKnee[OtherSide], ShinDirArr[OtherSide]) / ShinLenArr[OtherSide], 0.0, 1.0);
						const FVector ClosestOth = ShinKnee[OtherSide] + ShinDirArr[OtherSide] * (TOth * ShinLenArr[OtherSide]);
						if (FVector::DistSquared(GP, ClosestOth) < R2) continue;
					}
					const int32 SliceIdx = FMath::Clamp(FMath::FloorToInt((T - 0.25) / (0.50 / 3.0)), 0, 2);
					const double Ang = FMath::Atan2(FVector::DotProduct(Perp, BasisB), FVector::DotProduct(Perp, BasisA)) + PI;
					const int32 Sec = FMath::Clamp(FMath::FloorToInt32(static_cast<float>(Ang / (2.0 * PI) * 12.0)), 0, 11);
					SliceWrappedBits[SliceIdx] |= (1u << Sec);
				}
				for (int32 sl = 0; sl < 3; ++sl)
				{
					int32 WrappedCount = 0;
					for (int32 s = 0; s < 12; ++s) if (SliceWrappedBits[sl] & (1u << s)) ++WrappedCount;
					CheckpointPeakShinWrap = FMath::Max(CheckpointPeakShinWrap, static_cast<float>(WrappedCount) / 12.0f);
				}
			}

			// Evaluate lower-leg & dorsal-instep vertices tunneling outside an enclosing closed skirt shell
			int32 TunnelVerts = 0;
			if (bBaselineClosedSkirtTube && LowerLegAndFootBodyVerts.Num() > 0)
			{
				const double GlobalHemCoverFloorZ = static_cast<double>(Report.DetectedFloorZCm) +
					static_cast<double>(FMath::Max(rawP10AboveFloorCm, Report.BaselineHemMeanAboveFloorCm)) + 2.0;
				const double MaxAuditLegZ = BaselineHemAbsZ + FMath::Min(38.0, (GarmentMaxZ - GarmentMinZ) * 0.48);
				const FVector PelvisCenter = (LM.PelvisIdx != INDEX_NONE) ? TransformBodyBonePt(LM.PelvisIdx) : FVector::ZeroVector;
				TArray<float> SectorHemZs;
				SectorHemZs.Reserve(32);

				for (const int32 bv : LowerLegAndFootBodyVerts)
				{
					if (!LiveBodyPos.IsValidIndex(bv)) continue;
					const FVector BP(LiveBodyPos[bv]);
					if (BP.ContainsNaN()) continue;
					const double BZ = FVector::DotProduct(BP, CharUp);
					if (BZ > MaxAuditLegZ) continue;

					// Exclude downward-facing plantar sole vertices
					if (LiveBodyNorm.IsValidIndex(bv))
					{
						const FVector BN = FVector(LiveBodyNorm[bv]).GetSafeNormal();
						if (!BN.IsNearlyZero() && FVector::DotProduct(BN, CharUp) < -0.25) continue;
					}

					const double BL = FVector::DotProduct(BP - PelvisCenter, CharLeft);
					const double BF = FVector::DotProduct(BP - PelvisCenter, CharFwd);
					const double BodyRad = FMath::Sqrt(BL * BL + BF * BF);
					if (BodyRad < 1.0) continue;
					const FVector2D BodyDir2D(BL / BodyRad, BF / BodyRad);

					// Require BZ to sit cleanly above this azimuthal sector's hem opening (P35 + 2.0 cm clearance)
					// so bare ankles/heels peeking beneath a stride-tilted hem do not false-fire as wall tunneling.
					SectorHemZs.Reset();
					for (const int32 hv : HemVertices)
					{
						if (!LiveGarmentPos.IsValidIndex(hv) || LiveGarmentPos[hv].ContainsNaN()) continue;
						const FVector HP(LiveGarmentPos[hv]);
						const double HL = FVector::DotProduct(HP - PelvisCenter, CharLeft);
						const double HF = FVector::DotProduct(HP - PelvisCenter, CharFwd);
						const double HRad = FMath::Sqrt(HL * HL + HF * HF);
						if (HRad < 0.5) continue;
						if ((HL * BodyDir2D.X + HF * BodyDir2D.Y) / HRad >= 0.906) // within +-25 deg azimuthal cone
						{
							SectorHemZs.Add(static_cast<float>(FVector::DotProduct(HP, CharUp)));
						}
					}
					double EffectiveSectorHemFloorZ = GlobalHemCoverFloorZ;
					if (SectorHemZs.Num() > 0)
					{
						SectorHemZs.Sort();
						const double SectorBottomEdgeZ = static_cast<double>(PercentileSorted(SectorHemZs, 0.35f));
						EffectiveSectorHemFloorZ = FMath::Max(GlobalHemCoverFloorZ, SectorBottomEdgeZ + 2.0);
					}
					if (BZ < EffectiveSectorHemFloorZ) continue;

					double MaxSkirtRadInSector = -1.0;
					for (int32 gv = 0; gv < LiveGarmentPos.Num(); ++gv)
					{
						if (!OuterGarmentMask[gv] || IsArmGarmentVert[gv] || LiveGarmentPos[gv].ContainsNaN()) continue;
						const FVector GP(LiveGarmentPos[gv]);
						if (FMath::Abs(FVector::DotProduct(GP, CharUp) - BZ) > 2.2) continue;
						const double GL = FVector::DotProduct(GP - PelvisCenter, CharLeft);
						const double GF = FVector::DotProduct(GP - PelvisCenter, CharFwd);
						const double GRad = FMath::Sqrt(GL * GL + GF * GF);
						if (GRad < 0.5) continue;
						if ((GL * BodyDir2D.X + GF * BodyDir2D.Y) / GRad >= 0.906) // within +-25 deg cone
						{
							MaxSkirtRadInSector = FMath::Max(MaxSkirtRadInSector, GRad);
						}
					}
					if (MaxSkirtRadInSector > 0.0 && BodyRad > MaxSkirtRadInSector + 0.80)
					{
						++TunnelVerts;
						if (Report.TopOffenders.Num() < 24)
						{
							FOpticsVertexOffender Off;
							Off.VertexIndex = bv;
							Off.FrameIndex = CheckpointIdx;
							Off.IssueType = TEXT("LOWER_LEG_TUNNEL");
							Off.RegionName = BodyVertIsFoot[bv] ? TEXT("Foot") : TEXT("Shin");
							Off.LocationCm = BP;
							Off.SeverityMm = static_cast<float>((BodyRad - MaxSkirtRadInSector) * 10.0);
							Off.SecondaryMetricMm = static_cast<float>((BZ - EffectiveSectorHemFloorZ) * 10.0);
							Off.Detail = FString::Printf(
								TEXT("cp=%d v=%d %s Breakthrough=%.1fmm AboveHem=%.1fmm Pos=(%.1f,%.1f,%.1f)"),
								CheckpointIdx, bv, *Off.RegionName, Off.SeverityMm, Off.SecondaryMetricMm, BP.X, BP.Y, BP.Z);
							Report.TopOffenders.Add(MoveTemp(Off));
						}
					}
				}
			}

			// Measure mid-walk anterior waist-pouch outward bulge strictly BELOW the underbust horizon
			// (derived from skeleton Pelvis->Neck span, NEVER hardcoded +28 cm which reaches XL lower breasts!),
			// excluding open-front coats/capes (absent midline vertices) and subtracting live Body anterior abdomen bulge!
			float SampleWaistPouchMm = 0.0f;
			FVector SampleWaistPouchPos = FVector::ZeroVector;
			if (LM.PelvisIdx != INDEX_NONE && (GarmentMaxZ - LivePelvisZ) >= 20.0)
			{
				double TorsoSpanCm = 48.0;
				if (LM.NeckIdx != INDEX_NONE)
				{
					const double LiveNeckZ = FVector::DotProduct(TransformBodyBonePt(LM.NeckIdx), CharUp);
					if (LiveNeckZ - LivePelvisZ > 20.0)
					{
						TorsoSpanCm = LiveNeckZ - LivePelvisZ;
					}
				}
				const double WBotZ = LivePelvisZ + 1.5;
				// Strictly below underbust (~0.40 * Pelvis->Neck span, capped <= 20 cm above pelvis!)
				const double WTopZ = FMath::Min(GarmentMaxZ - 14.0, LivePelvisZ + FMath::Clamp(TorsoSpanCm * 0.40, 12.0, 20.0));
				if (WTopZ - WBotZ >= 8.0)
				{
					constexpr int32 NumWBins = 8;
					const double WStep = (WTopZ - WBotZ) / static_cast<double>(NumWBins);
					TArray<float> BinFwds[NumWBins];
					TArray<float> BodyBinFwds[NumWBins];
					int32 MidlineCenterCounts[NumWBins] = {};
					for (int32 gv = 0; gv < LiveGarmentPos.Num(); ++gv)
					{
						if (!OuterGarmentMask[gv] || IsArmGarmentVert[gv] || LiveGarmentPos[gv].ContainsNaN()) continue;
						const FVector RelG = FVector(LiveGarmentPos[gv]) - PelvisPtAtSample;
						const double GZ = FVector::DotProduct(FVector(LiveGarmentPos[gv]), CharUp);
						if (GZ < WBotZ || GZ > WTopZ) continue;
						const double GLatAbs = FMath::Abs(FVector::DotProduct(RelG, CharLeft));
						if (GLatAbs > 11.5) continue;
						const float GF = static_cast<float>(FVector::DotProduct(RelG, CharFwd));
						if (GF <= 1.0f) continue;
						const int32 B = FMath::Clamp(FMath::FloorToInt((WTopZ - GZ) / WStep), 0, NumWBins - 1);
						BinFwds[B].Add(GF);
						if (GLatAbs <= 3.5) ++MidlineCenterCounts[B];
					}
					int32 OccupiedMidlineBins = 0;
					for (int32 b = 0; b < NumWBins; ++b)
					{
						if (MidlineCenterCounts[b] >= 1) ++OccupiedMidlineBins;
					}
					const bool bOpenVerticalWaistFront = (OccupiedMidlineBins < 4);
					if (!bOpenVerticalWaistFront)
					{
						for (int32 bv = 0; bv < LiveBodyPos.Num(); ++bv)
						{
							if (!BodySkinMask[bv] || LiveBodyPos[bv].ContainsNaN()) continue;
							const FVector RelB = FVector(LiveBodyPos[bv]) - PelvisPtAtSample;
							const double BZ = FVector::DotProduct(FVector(LiveBodyPos[bv]), CharUp);
							if (BZ < WBotZ || BZ > WTopZ) continue;
							if (FMath::Abs(FVector::DotProduct(RelB, CharLeft)) > 11.5) continue;
							const float BF = static_cast<float>(FVector::DotProduct(RelB, CharFwd));
							if (BF <= 0.5f) continue;
							const int32 B = FMath::Clamp(FMath::FloorToInt((WTopZ - BZ) / WStep), 0, NumWBins - 1);
							BodyBinFwds[B].Add(BF);
						}
						float BinP85[NumWBins] = {};
						bool BinOk[NumWBins] = {};
						float BodyBinP85[NumWBins] = {};
						bool BodyBinOk[NumWBins] = {};
						int32 FirstB = INDEX_NONE, LastB = INDEX_NONE;
						for (int32 b = 0; b < NumWBins; ++b)
						{
							if (BinFwds[b].Num() >= 3)
							{
								BinFwds[b].Sort();
								BinP85[b] = PercentileSorted(BinFwds[b], 0.85f);
								BinOk[b] = true;
								if (FirstB == INDEX_NONE) FirstB = b;
								LastB = b;
							}
							if (BodyBinFwds[b].Num() >= 3)
							{
								BodyBinFwds[b].Sort();
								BodyBinP85[b] = PercentileSorted(BodyBinFwds[b], 0.85f);
								BodyBinOk[b] = true;
							}
						}
						if (FirstB != INDEX_NONE && LastB >= FirstB + 3)
						{
							for (int32 b = FirstB + 1; b < LastB; ++b)
							{
								if (!BinOk[b]) continue;
								// Require a strict local outward peak flanked by deeper valleys above AND below
								// (matching DrapeAndLayering Section 2b so smooth monotonic loose drapes score 0 mm!).
								int32 MinAboveIdx = INDEX_NONE;
								for (int32 sa = FirstB; sa < b; ++sa)
								{
									if (BinOk[sa] && (MinAboveIdx == INDEX_NONE || BinP85[sa] < BinP85[MinAboveIdx]))
									{
										MinAboveIdx = sa;
									}
								}
								int32 MinBelowIdx = INDEX_NONE;
								for (int32 sb = b + 1; sb <= LastB; ++sb)
								{
									if (BinOk[sb] && (MinBelowIdx == INDEX_NONE || BinP85[sb] < BinP85[MinBelowIdx]))
									{
										MinBelowIdx = sb;
									}
								}
								if (MinAboveIdx == INDEX_NONE || MinBelowIdx == INDEX_NONE) continue;
								if (BinP85[b] <= BinP85[MinAboveIdx] + 0.15f || BinP85[b] <= BinP85[MinBelowIdx] + 0.15f)
								{
									continue;
								}
								const float A = static_cast<float>(b - MinAboveIdx) / static_cast<float>(MinBelowIdx - MinAboveIdx);
								const float Chord = FMath::Lerp(BinP85[MinAboveIdx], BinP85[MinBelowIdx], A);
								float BulgeMm = FMath::Max(0.0f, (BinP85[b] - Chord) * 10.0f);
								if (BodyBinOk[b] && BodyBinOk[MinAboveIdx] && BodyBinOk[MinBelowIdx])
								{
									const float BodyChord = FMath::Lerp(BodyBinP85[MinAboveIdx], BodyBinP85[MinBelowIdx], A);
									const float BodyBellyMm = FMath::Max(0.0f, (BodyBinP85[b] - BodyChord) * 10.0f);
									BulgeMm = FMath::Max(0.0f, BulgeMm - BodyBellyMm);
								}
								if (BulgeMm > SampleWaistPouchMm)
								{
									SampleWaistPouchMm = BulgeMm;
									const double PeakZ = WTopZ - (static_cast<double>(b) + 0.5) * WStep;
									SampleWaistPouchPos = PelvisPtAtSample + CharUp * (PeakZ - LivePelvisZ) + CharFwd * static_cast<double>(BinP85[b]);
								}
							}
						}
					}
				}
			}

			FStrideRatchetCheckpointSample Samp;
			Samp.TimeSec = WalkTimeSec;
			Samp.PelvisCompensatedHemMeanZCm = MeanAboveFloorCm - static_cast<float>(PelvisBobDeltaCm);
			Samp.PelvisCompensatedAnteriorHemZCm = AnteriorMeanAboveFloorCm - static_cast<float>(PelvisBobDeltaCm);
			Samp.WaistPouchBulgeMm = SampleWaistPouchMm;
			Samp.RawHemP05AboveFloorCm = RawP05AboveFloorCm;
			Samp.HemLateralWidthCm = LatWidthCm;
			Samp.BellWidthRetentionRatio = LatWidthCm / FMath::Max(Report.BaselineHemLateralWidthCm, 1.0f);
			Samp.PeakShinWrapArcFraction = CheckpointPeakShinWrap;
			Samp.LowerLegTunnelingVertexCount = TunnelVerts;
			Report.Checkpoints.Add(Samp);
			if (SampleWaistPouchMm > Report.PeakWalkWaistPouchBulgeMm)
			{
				Report.PeakWalkWaistPouchBulgeMm = SampleWaistPouchMm;
				if (Config.MaxAllowedWalkWaistPouchMm > 0.0f && SampleWaistPouchMm > Config.MaxAllowedWalkWaistPouchMm && Report.TopOffenders.Num() < 24)
				{
					FOpticsVertexOffender Off;
					Off.FrameIndex = CheckpointIdx;
					Off.IssueType = TEXT("WAIST_POUCH_BUCKLE");
					Off.RegionName = TEXT("AnteriorWaist");
					Off.LocationCm = SampleWaistPouchPos;
					Off.SeverityMm = SampleWaistPouchMm;
					Off.Detail = FString::Printf(
						TEXT("cp=%d(t=%.2fs) AnteriorWaistPouch Bulge=%.1fmm > Max=%.1fmm Pos=(%.1f,%.1f,%.1f)"),
						CheckpointIdx, WalkTimeSec, SampleWaistPouchMm, Config.MaxAllowedWalkWaistPouchMm,
						SampleWaistPouchPos.X, SampleWaistPouchPos.Y, SampleWaistPouchPos.Z);
					Report.TopOffenders.Add(MoveTemp(Off));
				}
			}

			if (RawP05AboveFloorCm < 0.0f)
			{
				Report.WorstFloorSubmergenceMm = FMath::Max(Report.WorstFloorSubmergenceMm, -RawP05AboveFloorCm * 10.0f);
			}
			Report.PeakShinWrapArcFraction = FMath::Max(Report.PeakShinWrapArcFraction, CheckpointPeakShinWrap);
			Report.PeakLowerLegTunnelingVertexCount = FMath::Max(Report.PeakLowerLegTunnelingVertexCount, TunnelVerts);

			// Capture Early (idx 1), Mid (NumCheckpoints/2), and Final (NumCheckpoints-1) snapshots for 4-panel strip
			const int32 MidIdx = FMath::Max(1, NumCheckpoints / 2);
			if (CheckpointIdx == 1 && !bCapturedSnap[0])
			{
				SnapBodyPos[0] = LiveBodyPos; SnapGarmentPos[0] = LiveGarmentPos; bCapturedSnap[0] = true;
			}
			if (CheckpointIdx == MidIdx && !bCapturedSnap[1])
			{
				SnapBodyPos[1] = LiveBodyPos; SnapGarmentPos[1] = LiveGarmentPos; bCapturedSnap[1] = true;
			}
			if (CheckpointIdx == NumCheckpoints - 1 && !bCapturedSnap[2])
			{
				SnapBodyPos[2] = LiveBodyPos; SnapGarmentPos[2] = LiveGarmentPos; bCapturedSnap[2] = true;
			}
		};

		// Choose Live Continuous Component Stepping vs Asset-Level Pose Sweep
		UWorld* LiveWorld = GarmentSkinned ? GarmentSkinned->GetWorld() : (BodySkel ? BodySkel->GetWorld() : nullptr);
		const bool bCanStepLiveComponents = (IsValid(LiveWorld) && IsValid(BodySkel) && IsValid(GarmentSkinned));

		if (bCanStepLiveComponents)
		{
			struct FSavedAnimComp
			{
				TWeakObjectPtr<USkeletalMeshComponent> Comp;
				EAnimationMode::Type PrevMode = EAnimationMode::AnimationBlueprint;
				FSingleAnimationPlayData PrevData;
				bool bPrevEnableAnim = true;
				bool bPrevSuppress = false;
				bool bPrevAnimInEditor = false;
				bool bHadSNI = false;
				TWeakObjectPtr<UAnimationAsset> PrevSNIAsset;
				float PrevSNITime = 0.0f;
				bool bPrevSNIPlaying = false;
				bool bPrevSNILooping = false;
				float PrevSNIRate = 1.0f;
				TArray<FTransform> PrevCSTransforms;
			};
			auto CaptureAnimState = [](USkeletalMeshComponent* C) -> FSavedAnimComp
			{
				FSavedAnimComp S;
				S.Comp = C;
				if (!IsValid(C)) return S;
				(void)C->GetBoneSpaceTransformsView();
				S.PrevMode = C->GetAnimationMode();
				S.PrevData = C->AnimationData;
				S.bPrevEnableAnim = (C->bEnableAnimation != 0);
				S.bPrevSuppress = (C->bSuppressNotifyEventDispatch != 0);
				S.bPrevAnimInEditor = GetSkelUpdateAnimationInEditor(C);
				S.PrevCSTransforms = C->GetComponentSpaceTransforms();
				if (UAnimSingleNodeInstance* SNI = (S.PrevMode == EAnimationMode::AnimationSingleNode) ? C->GetSingleNodeInstance() : nullptr)
				{
					S.bHadSNI = true;
					S.PrevSNIAsset = SNI->GetCurrentAsset();
					S.PrevSNITime = SNI->GetCurrentTime();
					S.bPrevSNIPlaying = SNI->IsPlaying();
					S.bPrevSNILooping = SNI->IsLooping();
					S.PrevSNIRate = SNI->GetPlayRate();
				}
				return S;
			};
			auto RestoreAnimState = [](const FSavedAnimComp& S)
			{
				USkeletalMeshComponent* C = S.Comp.Get();
				if (!IsValid(C)) return;
				TWeakObjectPtr<USkeletalMeshComponent> WeakC(C);
				C->bSuppressNotifyEventDispatch = true;
				C->bEnableAnimation = true;
				if (S.PrevMode == EAnimationMode::AnimationSingleNode)
				{
					C->SetAnimationMode(EAnimationMode::AnimationSingleNode);
					C->AnimationData = S.PrevData;
					C->SetAnimation(S.bHadSNI ? S.PrevSNIAsset.Get() : S.PrevData.AnimToPlay.Get());
					C->SetPlayRate(S.PrevSNIRate);
					C->SetPosition(S.PrevSNITime, false);
					if (S.bPrevSNIPlaying) C->Play(S.bPrevSNILooping);
					else C->Stop();
				}
				else
				{
					C->AnimationData = S.PrevData;
					C->SetAnimationMode(S.PrevMode);
				}
				if (!WeakC.IsValid()) return;
				if (!S.bPrevEnableAnim && S.PrevCSTransforms.Num() > 0 &&
					WeakC->GetEditableComponentSpaceTransforms().Num() == S.PrevCSTransforms.Num())
				{
					struct FSkinnedFlipAccessor : public USkinnedMeshComponent
					{
						void MarkNeedFlipBothSlots()
						{
							bNeedToFlipSpaceBaseBuffers = true;
							bHasValidBoneTransform = false;
						}
					};
					WeakC->GetEditableComponentSpaceTransforms() = S.PrevCSTransforms;
					static_cast<FSkinnedFlipAccessor*>(static_cast<USkinnedMeshComponent*>(WeakC.Get()))->MarkNeedFlipBothSlots();
				}
				else
				{
					WeakC->TickAnimation(0.0f, false);
					if (!WeakC.IsValid()) return;
					WeakC->RefreshBoneTransforms(nullptr);
				}
				if (!WeakC.IsValid()) return;
				WeakC->FinalizeBoneTransform();
				if (!WeakC.IsValid()) return;
				WeakC->UpdateComponentToWorld();
				WeakC->RefreshFollowerComponents();
				WeakC->ClearMotionVector();
				WeakC->bEnableAnimation = S.bPrevEnableAnim;
				WeakC->MarkRenderDynamicDataDirty();
			};

			TArray<USkeletalMeshComponent*> IntermediateAnimComps;
			USkeletalMeshComponent* AnimDriver = ResolveExternalAnimationDriverComponent(BodySkel, Config.OptionalAnimationDriverComponent, &IntermediateAnimComps);
			const bool bHasExternalDriver = (IsValid(AnimDriver) && AnimDriver != BodySkel);
			const FSavedAnimComp SavedDriverAnim = CaptureAnimState(AnimDriver);
			const bool bPrevBodyEnableAnimForExt = (BodySkel->bEnableAnimation != 0);
			const bool bPrevBodyEnableUroForExt = (BodySkel->bEnableUpdateRateOptimizations != 0);
			const bool bGarmentIsSeparateSkel = (IsValid(GarmentSkel) && GarmentSkel != BodySkel);
			const bool bGarmentHasOwnAnimBP = bGarmentIsSeparateSkel &&
				(GarmentSkel->GetAnimationMode() == EAnimationMode::AnimationBlueprint && GarmentSkel->GetAnimInstance() != nullptr);
			const bool bScrubGarmentDirectly = bGarmentIsSeparateSkel && GarmentSkel != AnimDriver && !bGarmentHasOwnAnimBP && !GarmentSkel->LeaderPoseComponent.IsValid();
			const FSavedAnimComp SavedGarmentAnim = bScrubGarmentDirectly ? CaptureAnimState(GarmentSkel) : FSavedAnimComp();

			FSkeletalAuditGuardOptions ExtDriverGuardOpts;
			ExtDriverGuardOpts.bEnableEditorAnimation = !bPlay;
			ExtDriverGuardOpts.bEnableEditorCloth = false;
			ExtDriverGuardOpts.bForceEnableAnimation = true;
			FScopedSkeletalAuditGuard ExtDriverGuard;
			if (bHasExternalDriver && AnimDriver != GarmentSkel) ExtDriverGuard.Attach(AnimDriver, ExtDriverGuardOpts);

			TArray<TWeakObjectPtr<USkeletalMeshComponent>> WeakIntermediateComps;
			TArray<FScopedSkeletalAuditGuard> IntermediateGuards;
			for (USkeletalMeshComponent* IC : IntermediateAnimComps)
			{
				if (IsValid(IC) && IC != AnimDriver && IC != BodySkel && IC != GarmentSkel)
				{
					WeakIntermediateComps.Add(IC);
					IntermediateGuards.Emplace(IC, ExtDriverGuardOpts);
				}
			}

			struct FSavedClothComp
			{
				TWeakObjectPtr<USkeletalMeshComponent> Comp;
				int32 PrevForcedLod = 0;
				bool bAnimInEditor = false;
				bool bClothInEditor = false;
				EVisibilityBasedAnimTickOption VisTick = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
				bool bWaitParallel = false;
				bool bSuppress = false;
				bool bCreatedTempActors = false;
			};
			TArray<FSavedClothComp> SavedClothList;
			auto PrepClothComp = [&](USkeletalMeshComponent* C, int32 TargetActiveLod)
			{
				if (!IsValid(C) || !C->IsRegistered()) return;
				for (const FSavedClothComp& E : SavedClothList) if (E.Comp.Get() == C) return;
				FSavedClothComp St;
				St.Comp = C;
				St.PrevForcedLod = C->GetForcedLOD();
				St.bAnimInEditor = GetSkelUpdateAnimationInEditor(C);
				St.bClothInEditor = GetSkelUpdateClothInEditor(C);
				St.VisTick = C->VisibilityBasedAnimTickOption;
				St.bWaitParallel = (C->bWaitForParallelClothTask != 0);
				St.bSuppress = (C->bSuppressNotifyEventDispatch != 0);
				C->SetForcedLOD(TargetActiveLod + 1);
				C->UpdateLODStatus();
				if (!bPlay && !C->bDisableClothSimulation && C->GetSkeletalMeshAsset() && C->GetSkeletalMeshAsset()->GetMeshClothingAssets().Num() > 0)
				{
					C->bSuppressNotifyEventDispatch = true;
					C->bWaitForParallelClothTask = false;
					C->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
					SetSkelUpdateAnimationInEditor(C, true);
					SetSkelUpdateClothInEditor(C, true);
					if (C->GetClothingSimulationInteractor() == nullptr)
					{
						C->RecreateClothingActors();
						C->UpdateClothTransform();
						St.bCreatedTempActors = (C->GetClothingSimulationInteractor() != nullptr);
					}
				}
				SavedClothList.Add(St);
			};
			PrepClothComp(BodySkel, RawBodySurf.ActiveLOD);
			if (bGarmentIsSeparateSkel) PrepClothComp(GarmentSkel, RawGarmentSurf.ActiveLOD);
			if (bPlay) PlayStepper.SetExpectedMotion(AnimDriver, LocomotionAnimation);

			UPhysicsAsset* TempAddedGarmentPA = nullptr;
			if (!bPlay && bGarmentIsSeparateSkel && GarmentSkel->IsRegistered() &&
				GarmentSkel->GetClothCollisionSources().Num() == 0 && IsValid(BodySkel->GetPhysicsAsset()))
			{
				TempAddedGarmentPA = BodySkel->GetPhysicsAsset();
				GarmentSkel->AddClothCollisionSource(BodySkel, TempAddedGarmentPA);
				GarmentSkel->UpdateClothTransform();
			}

			FScopedIntCVarOverrides ScopedClothSync(/*bInFlushBeforeAndAfter=*/false);
			// In PIE hitch stress mode, preserve UE 5.9's default p.ChaosCloth.UseTimeStepSmoothing=1 so
			// variable-dt lag & leg-catching reproduces identically to live PIE!
			if (!bPieHitchMode && !bPlay)
			{
				ScopedClothSync.OverrideInt(TEXT("p.ChaosCloth.UseTimeStepSmoothing"), 0);
			}
			if (!bPlay) ScopedClothSync.OverrideInt(TEXT("p.ClothPhysics.WaitForParallelClothTask"), 0);

			TWeakObjectPtr<USkeletalMeshComponent> WeakAnimDriver(AnimDriver);
			TWeakObjectPtr<USkeletalMeshComponent> WeakBody(BodySkel);
			TWeakObjectPtr<USkeletalMeshComponent> WeakGarmentSkel(GarmentSkel);
			TWeakObjectPtr<USkinnedMeshComponent> WeakGarmentSkinned(GarmentSkinned);
			TWeakObjectPtr<UPhysicsAsset> WeakTempPA(TempAddedGarmentPA);
			TWeakObjectPtr<UWorld> WeakWorld(LiveWorld);
			FScopedChaosClothSimInEditorGuard ChaosClothGarmentGuard(bGarmentIsChaosClothComp && !bPlay ? GarmentSkinned : nullptr);
			FScopedCompanionFaceSync CompanionFaceSync;
			if (!bPlay) CompanionFaceSync.Attach(BodySkel, AnimDriver, &IntermediateAnimComps, GarmentSkinned);

			ON_SCOPE_EXIT
			{
				if (USkeletalMeshComponent* B = WeakBody.Get(); IsValid(B))
				{
					B->WaitForExistingParallelClothSimulation_GameThread();
				}
				if (USkeletalMeshComponent* G = WeakGarmentSkel.Get(); IsValid(G) && G != WeakBody.Get())
				{
					G->WaitForExistingParallelClothSimulation_GameThread();
				}
				if (Config.bRestoreStateOnExit)
				{
					if (UPhysicsAsset* AddedPA = WeakTempPA.Get(); IsValid(AddedPA) && WeakGarmentSkel.IsValid() && WeakBody.IsValid())
					{
						WeakGarmentSkel->RemoveClothCollisionSource(WeakBody.Get(), AddedPA);
					}
					for (const FSavedClothComp& S : SavedClothList)
					{
						if (USkeletalMeshComponent* C = S.Comp.Get(); IsValid(C))
						{
							C->SetForcedLOD(S.PrevForcedLod);
							C->UpdateLODStatus();
						}
					}
					RestoreAnimState(SavedDriverAnim);
					for (const TWeakObjectPtr<USkeletalMeshComponent>& WeakIC : WeakIntermediateComps)
					{
						if (USkeletalMeshComponent* IC = WeakIC.Get(); IsValid(IC))
						{
							IC->TickAnimation(0.0f, false);
							if (USkeletalMeshComponent* IC2 = WeakIC.Get(); IsValid(IC2))
							{
								IC2->RefreshBoneTransforms(nullptr);
								if (USkeletalMeshComponent* IC3 = WeakIC.Get(); IsValid(IC3))
								{
									FinalizeBoneTransformsAndRefreshFollowers(IC3, /*bMarkRenderDirty=*/true);
								}
							}
						}
					}
					if (bHasExternalDriver)
					{
						if (USkeletalMeshComponent* B = WeakBody.Get(); IsValid(B))
						{
							B->TickAnimation(0.0f, false);
							if (USkeletalMeshComponent* B2 = WeakBody.Get(); IsValid(B2))
							{
								B2->RefreshBoneTransforms(nullptr);
								if (USkeletalMeshComponent* B3 = WeakBody.Get(); IsValid(B3))
								{
									FinalizeBoneTransformsAndRefreshFollowers(B3, /*bMarkRenderDirty=*/true);
								}
							}
						}
					}
					if (bScrubGarmentDirectly)
					{
						RestoreAnimState(SavedGarmentAnim);
					}
					else if (USkeletalMeshComponent* GAnimBp = WeakGarmentSkel.Get();
						IsValid(GAnimBp) && GAnimBp != WeakBody.Get() && GAnimBp != WeakAnimDriver.Get() &&
						!GAnimBp->LeaderPoseComponent.IsValid() &&
						(GAnimBp->GetAnimInstance() != nullptr || GAnimBp->GetPostProcessInstance() != nullptr))
					{
						// Re-evaluate CopyPoseFromMesh garment onto restored Body BEFORE recreating/resetting cloth!
						GAnimBp->TickAnimation(0.0f, false);
						if (USkeletalMeshComponent* GAnimBp2 = WeakGarmentSkel.Get(); IsValid(GAnimBp2))
						{
							GAnimBp2->RefreshBoneTransforms(nullptr);
							if (USkeletalMeshComponent* GAnimBp3 = WeakGarmentSkel.Get(); IsValid(GAnimBp3))
							{
								FinalizeBoneTransformsAndRefreshFollowers(GAnimBp3, /*bMarkRenderDirty=*/true);
							}
						}
					}
				}
				// Always restore internal notify-suppression and tick-dispatch flags BEFORE RecreateClothingActors()
				// (UE 5.9 RecreateClothingActors inspects bUpdateClothInEditor to release transient Editor clothing actors).
				for (const FSavedClothComp& S : SavedClothList)
				{
					if (USkeletalMeshComponent* C = S.Comp.Get(); IsValid(C))
					{
						C->bSuppressNotifyEventDispatch = S.bSuppress;
						SetSkelUpdateAnimationInEditor(C, S.bAnimInEditor);
						SetSkelUpdateClothInEditor(C, S.bClothInEditor);
						C->VisibilityBasedAnimTickOption = S.VisTick;
						C->bWaitForParallelClothTask = S.bWaitParallel;
						if (Config.bRestoreStateOnExit && !bPlay)
						{
							C->RecreateClothingActors();
							C->UpdateClothTransform();
						}
					}
				}
				if (Config.bRestoreStateOnExit && bPlay)
				{
					PlayStepper.ResetCloth();
				}
				else if (Config.bRestoreStateOnExit && bGarmentIsChaosClothComp)
				{
					if (USkinnedMeshComponent* GChaos = WeakGarmentSkinned.Get(); IsValid(GChaos))
					{
						ResetClothSimulationAfterPoseRestore(GChaos);
					}
				}
				if (Config.bRestoreStateOnExit)
				{
					CompanionFaceSync.SyncPoseFromBody(/*bMarkRenderDirty=*/true);
				}
				if (bHasExternalDriver || bPlay)
				{
					if (USkeletalMeshComponent* B = WeakBody.Get(); IsValid(B))
					{
						B->bEnableAnimation = bPrevBodyEnableAnimForExt;
						B->bEnableUpdateRateOptimizations = bPrevBodyEnableUroForExt;
					}
				}
				if (USkeletalMeshComponent* D = SavedDriverAnim.Comp.Get(); IsValid(D))
				{
					D->bSuppressNotifyEventDispatch = SavedDriverAnim.bPrevSuppress;
					SetSkelUpdateAnimationInEditor(D, SavedDriverAnim.bPrevAnimInEditor);
				}
				if (bScrubGarmentDirectly)
				{
					if (USkeletalMeshComponent* G = SavedGarmentAnim.Comp.Get(); IsValid(G))
					{
						G->bSuppressNotifyEventDispatch = SavedGarmentAnim.bPrevSuppress;
						SetSkelUpdateAnimationInEditor(G, SavedGarmentAnim.bPrevAnimInEditor);
					}
				}
				if (UWorld* W = WeakWorld.Get(); IsValid(W))
				{
					W->SendAllEndOfFrameUpdates();
				}
			};

			auto InitSingleNodeScrub = [&](USkeletalMeshComponent* C)
			{
				if (!IsValid(C) || !C->IsRegistered()) return;
				C->bSuppressNotifyEventDispatch = true;
				C->bEnableAnimation = true;
				SetSkelUpdateAnimationInEditor(C, true);
				C->SetAnimationMode(EAnimationMode::AnimationSingleNode);
				if (C->GetSingleNodeInstance() == nullptr) C->InitAnim(true);
				C->SetAnimation(LocomotionAnimation);
				C->Stop();
			};
			InitSingleNodeScrub(AnimDriver);
			if (bHasExternalDriver && IsValid(BodySkel) && BodySkel->IsRegistered())
			{
				BodySkel->bSuppressNotifyEventDispatch = true;
				BodySkel->bEnableAnimation = true;
				BodySkel->bEnableUpdateRateOptimizations = false;
				BodySkel->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
				SetSkelUpdateAnimationInEditor(BodySkel, true);
			}
			if (bScrubGarmentDirectly) InitSingleNodeScrub(GarmentSkel);
			if (bPlay)
			{
				// Off-screen bodies may skip posing, and the motion must be the same in every run.
				for (USkeletalMeshComponent* C : { AnimDriver, BodySkel })
				{
					if (!IsValid(C)) continue;
					C->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
					C->bEnableUpdateRateOptimizations = false;
				}
			}

			auto StepOneSubstep = [&](float AnimClipTimeSec, float StepDeltaSec)
			{
				if (bPlay)
				{
					if (USkeletalMeshComponent* D = WeakAnimDriver.Get(); IsValid(D)) D->SetPosition(AnimClipTimeSec, false);
					if (USkeletalMeshComponent* G = WeakGarmentSkel.Get(); bScrubGarmentDirectly && IsValid(G)) G->SetPosition(AnimClipTimeSec, false);
					if (!PlayStepper.StepFrame(StepDeltaSec)) return;
					++Report.TotalSimulatedSubsteps;
					if (PlayStepper.IsGarmentSimulating()) Report.bSteppedLiveClothSimulation = true;
					return;
				}
				if (bHasExternalDriver)
				{
					if (USkeletalMeshComponent* D = WeakAnimDriver.Get(); IsValid(D) && D->IsRegistered())
					{
						D->SetPosition(AnimClipTimeSec, false);
						D->TickAnimation(StepDeltaSec, false);
						if (!WeakAnimDriver.IsValid()) return;
						D->RefreshBoneTransforms(nullptr);
						if (!WeakAnimDriver.IsValid()) return;
						D->UpdateComponentToWorld();
						FinalizeBoneTransformsAndRefreshFollowers(D, /*bMarkRenderDirty=*/false);
						if (!WeakAnimDriver.IsValid()) return;
					}
					for (const TWeakObjectPtr<USkeletalMeshComponent>& WeakIC : WeakIntermediateComps)
					{
						if (USkeletalMeshComponent* IC = WeakIC.Get(); IsValid(IC) && IC->IsRegistered())
						{
							IC->TickAnimation(StepDeltaSec, false);
							if (!WeakIC.IsValid()) return;
							IC->RefreshBoneTransforms(nullptr);
							if (!WeakIC.IsValid()) return;
							IC->UpdateComponentToWorld();
							FinalizeBoneTransformsAndRefreshFollowers(IC, /*bMarkRenderDirty=*/false);
							if (!WeakIC.IsValid()) return;
						}
					}
				}
				USkeletalMeshComponent* B = WeakBody.Get();
				if (!IsValid(B) || !B->IsRegistered()) return;
				if (!bHasExternalDriver)
				{
					B->SetPosition(AnimClipTimeSec, false);
				}
				B->TickAnimation(StepDeltaSec, false);
				if (!WeakBody.IsValid()) return;
				B->RefreshBoneTransforms(nullptr);
				if (!WeakBody.IsValid()) return;
				B->UpdateComponentToWorld();
				FinalizeBoneTransformsAndRefreshFollowers(B, /*bMarkRenderDirty=*/false);
				if (!WeakBody.IsValid()) return;
				CompanionFaceSync.SyncPoseFromBody(/*bMarkRenderDirty=*/false);
				B = WeakBody.Get();
				if (!IsValid(B)) return;
				TickActorNonSkeletalHelperComponents(B->GetOwner(), StepDeltaSec);
				B = WeakBody.Get();
				if (!IsValid(B) || !B->IsRegistered()) return;
				if (!B->bDisableClothSimulation && B->GetClothingSimulationInteractor() != nullptr)
				{
					B->TickClothing(StepDeltaSec, B->ClothTickFunction);
					if (WeakBody.IsValid())
					{
						B->WaitForExistingParallelClothSimulation_GameThread();
					}
				}

				if (USkinnedMeshComponent* GSkinned = WeakGarmentSkinned.Get(); IsValid(GSkinned) && GSkinned->IsRegistered())
				{
					if (USkeletalMeshComponent* GSkel = WeakGarmentSkel.Get(); IsValid(GSkel) && GSkel != WeakBody.Get())
					{
						if (GSkel != WeakAnimDriver.Get())
						{
							if (bScrubGarmentDirectly)
							{
								GSkel->SetPosition(AnimClipTimeSec, false);
							}
							if (bScrubGarmentDirectly || bGarmentHasOwnAnimBP || GSkel->GetPostProcessInstance() != nullptr)
							{
								GSkel->TickAnimation(StepDeltaSec, false);
								if (!WeakGarmentSkel.IsValid()) return;
								GSkel->RefreshBoneTransforms(nullptr);
								if (!WeakGarmentSkel.IsValid()) return;
								GSkel->UpdateComponentToWorld();
								GSkel->FinalizeBoneTransform();
							}
						}
						GSkel = WeakGarmentSkel.Get();
						if (IsValid(GSkel) && !GSkel->bDisableClothSimulation && GSkel->GetClothingSimulationInteractor() != nullptr)
						{
							GSkel->TickClothing(StepDeltaSec, GSkel->ClothTickFunction);
							if (WeakGarmentSkel.IsValid())
							{
								GSkel->WaitForExistingParallelClothSimulation_GameThread();
							}
							Report.bSteppedLiveClothSimulation = true;
						}
					}
					else if (GSkinned == WeakBody.Get() && WeakBody.IsValid() && WeakBody->GetClothingSimulationInteractor() != nullptr)
					{
						Report.bSteppedLiveClothSimulation = true;
					}
					else if (bGarmentIsChaosClothComp && IsValid(GSkinned))
					{
						if (StepChaosClothComponentSync(GSkinned, StepDeltaSec))
						{
							Report.bSteppedLiveClothSimulation = true;
						}
					}
				}
				++Report.TotalSimulatedSubsteps;
			};

			TUniquePtr<FCaptureSession> GpuCheckpointSession;
			TWeakObjectPtr<USkinnedMeshComponent> WeakCompanionFaceForGpu;
			if (Config.bUseGpuVramReadback && Report.bUsedHardwareRhi && IsValid(LiveWorld))
			{
				GpuCheckpointSession = MakeUnique<FCaptureSession>(LiveWorld, 256, /*bInEnableHardwareRhi=*/true);
				WeakCompanionFaceForGpu = FindCompanionFaceSkinnedComponent(BodySkel);
			}

			auto MeasureQuickCurrentHemZCm = [&]() -> double
			{
				if (!WeakGarmentSkinned.IsValid()) return 0.0;
				TArray<FTransform> LiveBodyCS, LiveGarmentCS;
				ResolveLiveSkinnedPoseCS(WeakBody.Get(), BodyMesh, {}, nullptr, FTransform::Identity, LiveBodyCS);
				ResolveLiveSkinnedPoseCS(WeakGarmentSkinned.Get(), GarmentMesh, LiveBodyCS, BodyMesh, BodyToGarment, LiveGarmentCS);
				TArray<FVector3f> LiveGarmentPos, LiveGarmentNorm;
				SkinRawSurfaceToSpace(RawGarmentSurf, GarmentMesh, LiveGarmentCS, FTransform::Identity, LiveGarmentPos, LiveGarmentNorm);
				if (WeakGarmentSkel.IsValid() && GarmentAsSkelMesh != nullptr)
				{
					TMap<int32, FClothSimulData> SimMap;
					FMatrix DummyL2W = FMatrix::Identity;
					float ClothBlendW = 0.0f;
					WeakGarmentSkel->GetUpdateClothSimulationData_AnyThread(SimMap, DummyL2W, ClothBlendW);
					if (ClothBlendW > 1.0e-3f && SimMap.Num() > 0)
					{
						ReconstructMappedRenderClothFromLiveSim(GarmentAsSkelMesh, RawGarmentSurf.ActiveLOD, SimMap, LiveGarmentPos);
					}
				}
				else if (bGarmentIsChaosClothComp)
				{
					FActualGpuMeshReadbackData ChaosRead;
					if (ExtractActualWorldGeometryForPrimitive(WeakGarmentSkinned.Get(), ChaosRead) &&
						ChaosRead.WorldPositions.Num() == LiveGarmentPos.Num())
					{
						const FTransform GarmentW2L = WeakGarmentSkinned->GetComponentTransform().Inverse();
						for (int32 gv = 0; gv < LiveGarmentPos.Num(); ++gv)
						{
							if (!ChaosRead.WorldPositions[gv].ContainsNaN())
							{
								LiveGarmentPos[gv] = FVector3f(GarmentW2L.TransformPosition(ChaosRead.WorldPositions[gv]));
							}
						}
					}
				}
				double SumZ = 0.0;
				int32 Cnt = 0;
				for (const int32 hv : HemVertices)
				{
					if (LiveGarmentPos.IsValidIndex(hv) && !LiveGarmentPos[hv].ContainsNaN())
					{
						SumZ += FVector::DotProduct(FVector(LiveGarmentPos[hv]), CharUp);
						++Cnt;
					}
				}
				return (Cnt > 0) ? (SumZ / static_cast<double>(Cnt)) : 0.0;
			};

			auto SampleCurrentLiveState = [&](int32 CheckpointIdx, float WalkT)
			{
				if (!WeakBody.IsValid() || !WeakGarmentSkinned.IsValid()) return;
				TArray<FTransform> LiveBodyCS;
				ResolveLiveSkinnedPoseCS(WeakBody.Get(), BodyMesh, {}, nullptr, FTransform::Identity, LiveBodyCS);
				TArray<FVector3f> LiveBodyPos, LiveBodyNorm;
				SkinRawSurfaceToSpace(RawBodySurf, BodyMesh, LiveBodyCS, BodyToGarment, LiveBodyPos, LiveBodyNorm);

				TArray<FTransform> LiveGarmentCS;
				ResolveLiveSkinnedPoseCS(WeakGarmentSkinned.Get(), GarmentMesh, LiveBodyCS, BodyMesh, BodyToGarment, LiveGarmentCS);
				TArray<FVector3f> LiveGarmentPos, LiveGarmentNorm;
				SkinRawSurfaceToSpace(RawGarmentSurf, GarmentMesh, LiveGarmentCS, FTransform::Identity, LiveGarmentPos, LiveGarmentNorm);

				bool bReadCheckpointFromGpu = false;
				if (GpuCheckpointSession.IsValid() && WeakBody.IsValid() && WeakGarmentSkinned.IsValid())
				{
					// Advance engine/scene frame counter in live unpaused PIE so multi-checkpoint SVEs never deduplicate!
					if (UWorld* W = WeakWorld.Get(); IsValid(W) && W->IsGameWorld() && !W->IsPaused())
					{
						++GFrameCounter;
						if (W->Scene) W->Scene->IncrementFrameNumber();
					}
					const FActualGpuMeshReadbackData* BodyGpu = nullptr;
					const FActualGpuMeshReadbackData* GarmentGpu = nullptr;
					if (DispatchAndReadBodyBeforeGarmentGpuGeometry(
						*GpuCheckpointSession, WeakBody.Get(), WeakGarmentSkinned.Get(), WeakCompanionFaceForGpu.Get(),
						BodyGpu, GarmentGpu, nullptr, /*bPrepareSession=*/true) &&
						BodyGpu && GarmentGpu && GarmentGpu->bReadFromGpuVram &&
						BodyGpu->bVerticesInRenderOrder && GarmentGpu->bVerticesInRenderOrder &&
						BodyGpu->ActiveLOD == RawBodySurf.ActiveLOD && GarmentGpu->ActiveLOD == RawGarmentSurf.ActiveLOD &&
						BodyGpu->WorldPositions.Num() == RawBodySurf.RestPos.Num() &&
						GarmentGpu->WorldPositions.Num() == RawGarmentSurf.RestPos.Num() &&
						WeakGarmentSkinned.IsValid())
					{
						const FTransform GarmentW2L = WeakGarmentSkinned->GetComponentTransform().Inverse();
						for (int32 bv = 0; bv < LiveBodyPos.Num(); ++bv)
						{
							if (!BodyGpu->WorldPositions[bv].ContainsNaN())
							{
								LiveBodyPos[bv] = FVector3f(GarmentW2L.TransformPosition(BodyGpu->WorldPositions[bv]));
							}
							if (BodyGpu->WorldNormals.IsValidIndex(bv) && !BodyGpu->WorldNormals[bv].ContainsNaN())
							{
								LiveBodyNorm[bv] = FVector3f(GarmentW2L.TransformVectorNoScale(BodyGpu->WorldNormals[bv]).GetSafeNormal());
							}
						}
						for (int32 gv = 0; gv < LiveGarmentPos.Num(); ++gv)
						{
							if (!GarmentGpu->WorldPositions[gv].ContainsNaN())
							{
								LiveGarmentPos[gv] = FVector3f(GarmentW2L.TransformPosition(GarmentGpu->WorldPositions[gv]));
							}
						}
						bReadCheckpointFromGpu = true;
						Report.bUsedGpuVramCheckpoints = true;
					}
				}

				if (!bReadCheckpointFromGpu)
				{
					if (USkeletalMeshComponent* GSkel = WeakGarmentSkel.Get(); IsValid(GSkel) && GarmentAsSkelMesh != nullptr)
					{
						TMap<int32, FClothSimulData> SimMap;
						FMatrix DummyL2W = FMatrix::Identity;
						float ClothBlendW = 0.0f;
						GSkel->GetUpdateClothSimulationData_AnyThread(SimMap, DummyL2W, ClothBlendW);
						if (ClothBlendW > 1.0e-3f && SimMap.Num() > 0)
						{
							if (ReconstructMappedRenderClothFromLiveSim(GarmentAsSkelMesh, RawGarmentSurf.ActiveLOD, SimMap, LiveGarmentPos))
							{
								Report.bSteppedLiveClothSimulation = true;
							}
						}
					}
					else if (bGarmentIsChaosClothComp && WeakGarmentSkinned.IsValid())
					{
						FActualGpuMeshReadbackData ChaosRead;
						if (ExtractActualWorldGeometryForPrimitive(WeakGarmentSkinned.Get(), ChaosRead) &&
							ChaosRead.WorldPositions.Num() == LiveGarmentPos.Num())
						{
							const FTransform GarmentW2L = WeakGarmentSkinned->GetComponentTransform().Inverse();
							for (int32 gv = 0; gv < LiveGarmentPos.Num(); ++gv)
							{
								if (!ChaosRead.WorldPositions[gv].ContainsNaN())
								{
									LiveGarmentPos[gv] = FVector3f(GarmentW2L.TransformPosition(ChaosRead.WorldPositions[gv]));
								}
							}
						}
					}
				}
				RecordCheckpoint(CheckpointIdx, WalkT, LiveBodyCS, LiveBodyPos, LiveBodyNorm, LiveGarmentPos);
			};

			// 1. Initial gravity warmup at t = 0 + equilibrium convergence check so baseline is never snapped mid-drop!
			if (bPlay) PlayStepper.ResetCloth();
			const int32 WarmupSteps = FMath::Max(1, FMath::RoundToInt32(SafeWarmupDur * SafeHz));
			for (int32 w = 0; w < WarmupSteps; ++w)
			{
				StepOneSubstep(0.0f, SubDt);
			}
			if (Config.bWaitForGravityEquilibrium && Report.bSteppedLiveClothSimulation)
			{
				double PrevHemZ = MeasureQuickCurrentHemZCm();
				float ExtraWarmSec = 0.0f;
				const int32 BurstSteps = FMath::Max(1, FMath::RoundToInt32(0.15f * SafeHz));
				while (ExtraWarmSec < 1.50f && (!bPlay || PlayStepper.IsActive()))
				{
					for (int32 w = 0; w < BurstSteps; ++w) StepOneSubstep(0.0f, SubDt);
					ExtraWarmSec += static_cast<float>(BurstSteps) * SubDt;
					const double CurHemZ = MeasureQuickCurrentHemZCm();
					if (FMath::Abs(CurHemZ - PrevHemZ) < 0.12) // < 8 mm/s equilibrium velocity
					{
						break;
					}
					PrevHemZ = CurHemZ;
				}
			}
			SampleCurrentLiveState(0, 0.0f);

			// 2. Continuous multi-stride walk with ZERO cloth resets!
			// In PIE hitch stress mode, inject realistic 1.85x frame-time hitch pulses every 12 frames.
			float AccumulatedWalkT = 0.0f;
			int32 NextCheckpoint = 1;
			int32 WalkFrameIdx = 0;
			const int32 MaxSafetySteps = FMath::Max(NumCheckpoints * 2, FMath::CeilToInt32(SafeWalkDur * SafeHz * 1.5f) + 8);
			while (AccumulatedWalkT < SafeWalkDur - 1.0e-4f && WalkFrameIdx < MaxSafetySteps && (!bPlay || PlayStepper.IsActive()))
			{
				++WalkFrameIdx;
				float ThisDt = SubDt;
				if (bPieHitchMode && (WalkFrameIdx % 12 == 0))
				{
					ThisDt = FMath::Clamp(SubDt * 1.85f, SubDt, 0.050f);
				}
				if (AccumulatedWalkT + ThisDt > SafeWalkDur)
				{
					ThisDt = FMath::Max(1.0e-3f, SafeWalkDur - AccumulatedWalkT);
				}
				AccumulatedWalkT += ThisDt;
				const float AnimCursorSec = AccumulatedWalkT * SafeRateScale;
				const float ClipT = (SafeWalkDur * SafeRateScale <= ClipLen + 1.0e-3f)
					? FMath::Min(AnimCursorSec, ClipLen)
					: FMath::Fmod(AnimCursorSec, ClipLen);
				StepOneSubstep(ClipT, ThisDt);

				const float TargetCheckpointT = (NextCheckpoint < NumCheckpoints)
					? (static_cast<float>(NextCheckpoint) / static_cast<float>(NumCheckpoints - 1)) * SafeWalkDur
					: SafeWalkDur;
				if (NextCheckpoint < NumCheckpoints && (AccumulatedWalkT + 1.0e-4f >= TargetCheckpointT || AccumulatedWalkT >= SafeWalkDur - 1.0e-4f))
				{
					SampleCurrentLiveState(NextCheckpoint, AccumulatedWalkT);
					++NextCheckpoint;
					// Under very low PIE FPS + high CheckpointCount, advance past any skipped intermediate slots
					while (NextCheckpoint < NumCheckpoints - 1 &&
						AccumulatedWalkT + 1.0e-4f >= (static_cast<float>(NextCheckpoint) / static_cast<float>(NumCheckpoints - 1)) * SafeWalkDur)
					{
						++NextCheckpoint;
					}
				}
			}
			if (NextCheckpoint < NumCheckpoints && Report.Checkpoints.Num() < NumCheckpoints)
			{
				SampleCurrentLiveState(NumCheckpoints - 1, AccumulatedWalkT);
			}
		}
		else
		{
			// Asset-level / static fallback: evaluate animation poses deterministically across checkpoints
			for (int32 c = 0; c < NumCheckpoints; ++c)
			{
				const float WalkT = (NumCheckpoints > 1)
					? (static_cast<float>(c) / static_cast<float>(NumCheckpoints - 1)) * SafeWalkDur
					: 0.0f;
				TArray<FTransform> BodyPoseCS;
				if (!EvaluateAnimSequencePoseCS(LocomotionAnimation, BodyMesh, WalkT, BodyPoseCS))
				{
					BodyPoseCS = BodyRefCS;
				}
				TArray<FTransform> GarmentPoseCS;
				if (!EvaluateAnimSequencePoseCS(LocomotionAnimation, GarmentMesh, WalkT, GarmentPoseCS))
				{
					BuildRefBoneCS(GarmentRefSkel, GarmentPoseCS);
				}

				TArray<FVector3f> LiveBodyPos, LiveBodyNorm, LiveGarmentPos, LiveGarmentNorm;
				SkinRawSurfaceToSpace(RawBodySurf, BodyMesh, BodyPoseCS, BodyToGarment, LiveBodyPos, LiveBodyNorm);
				SkinRawSurfaceToSpace(RawGarmentSurf, GarmentMesh, GarmentPoseCS, FTransform::Identity, LiveGarmentPos, LiveGarmentNorm);
				RecordCheckpoint(c, WalkT, BodyPoseCS, LiveBodyPos, LiveBodyNorm, LiveGarmentPos);
			}
		}

		Report.EvaluatedCheckpointCount = Report.Checkpoints.Num();
		if (Report.EvaluatedCheckpointCount < 2)
		{
			Report.Play = PlayStepper.GetStats();
			if (ApplyPlayStepVerdict(Report.Play, Report.bPassed, Report.FailureCode, Report.FailureCodes))
			{
				Report.FailureCodes.AddUnique(TEXT("STRIDE_RATCHET_UNREADABLE_GEOMETRY"));
				const FString PlayCode = Report.FailureCode;
				return FailWith(*PlayCode, TEXT("The requested motion did not play through, and fewer than 2 checkpoints were recorded."));
			}
			return FailWith(TEXT("STRIDE_RATCHET_UNREADABLE_GEOMETRY"), TEXT("Failed to record >= 2 valid walk checkpoints."));
		}

		// Compute late-walk trough-to-baseline irreversible ratchet rise (360-deg mean + anterior sector) & linear drift slope
		const float BaselineCompZ = Report.Checkpoints[0].PelvisCompensatedHemMeanZCm;
		const float BaselineAntCompZ = Report.Checkpoints[0].PelvisCompensatedAnteriorHemZCm;
		const int32 LateStartIdx = FMath::Max(1, Report.EvaluatedCheckpointCount / 2);
		float MinLateCompZ = FLT_MAX;
		float MinLateAntCompZ = FLT_MAX;
		float MinLateBellRet = 1.0f;
		for (int32 c = LateStartIdx; c < Report.EvaluatedCheckpointCount; ++c)
		{
			MinLateCompZ = FMath::Min(MinLateCompZ, Report.Checkpoints[c].PelvisCompensatedHemMeanZCm);
			MinLateAntCompZ = FMath::Min(MinLateAntCompZ, Report.Checkpoints[c].PelvisCompensatedAnteriorHemZCm);
			MinLateBellRet = FMath::Min(MinLateBellRet, Report.Checkpoints[c].BellWidthRetentionRatio);
		}
		if (MinLateCompZ < FLT_MAX)
		{
			Report.NetHemRatchetRiseMm = FMath::Max(0.0f, (MinLateCompZ - BaselineCompZ) * 10.0f);
		}
		if (MinLateAntCompZ < FLT_MAX)
		{
			Report.AnteriorSectorNetHemRiseMm = FMath::Max(0.0f, (MinLateAntCompZ - BaselineAntCompZ) * 10.0f);
		}
		Report.MinLateBellWidthRetentionRatio = MinLateBellRet;

		// Closed-skirt hem circumference vs peak stride envelope ratio — strictly gated on hems that actually
		// reach below mid-thigh (knee/shin/ankle skirts) so shirts, hip tunics, and mini-skirts above the knee never false-fire!
		bool bAuditedHemGirthForSkirt = false;
		if (bBaselineClosedSkirtTube && !Report.bDetectedBifurcatedTrousers && Report.MeasuredHemCircumferenceCm > 5.0f)
		{
			double MidThighAboveFloorCm = 52.0;
			if (LM.ThighL != INDEX_NONE && LM.CalfL != INDEX_NONE)
			{
				const double ZHip = FVector::DotProduct(BodyRefCS[LM.ThighL].GetLocation(), CharUp) - static_cast<double>(Report.DetectedFloorZCm);
				const double ZKnee = FVector::DotProduct(BodyRefCS[LM.CalfL].GetLocation(), CharUp) - static_cast<double>(Report.DetectedFloorZCm);
				if (ZHip > ZKnee + 6.0)
				{
					MidThighAboveFloorCm = FMath::Lerp(ZKnee, ZHip, 0.35);
				}
			}
			if (static_cast<double>(Report.BaselineHemMeanAboveFloorCm) <= MidThighAboveFloorCm && PeakHemHeightStrideSepCm >= 12.0f)
			{
				const float RequiredMinGirthCm = 2.0f * PeakHemHeightStrideSepCm + 20.0f; // 2x leg separation at hem height + 2x shin diameter
				Report.HemGirthToStrideEnvelopeRatio = Report.MeasuredHemCircumferenceCm / FMath::Max(RequiredMinGirthCm, 10.0f);
				bAuditedHemGirthForSkirt = true;
			}
		}

		// Linear regression slope of PelvisCompensatedHemMeanZCm (in mm) vs TimeSec
		{
			double SumT = 0.0, SumY = 0.0, SumTT = 0.0, SumTY = 0.0;
			const int32 N = Report.EvaluatedCheckpointCount;
			for (const FStrideRatchetCheckpointSample& C : Report.Checkpoints)
			{
				const double T = static_cast<double>(C.TimeSec);
				const double Y = static_cast<double>(C.PelvisCompensatedHemMeanZCm) * 10.0;
				SumT += T; SumY += Y; SumTT += T * T; SumTY += T * Y;
			}
			const double Den = static_cast<double>(N) * SumTT - SumT * SumT;
			if (FMath::Abs(Den) > 1.0e-6)
			{
				Report.HemElevationSlopeMmPerSec = static_cast<float>((static_cast<double>(N) * SumTY - SumT * SumY) / Den);
			}
		}

		// Evaluate prioritized failure codes
		if (Report.WorstFloorSubmergenceMm > FMath::Max(Config.MaxAllowedFloorSubmergenceMm, 0.5f))
		{
			Report.FailureCodes.AddUnique(TEXT("GARMENT_HEM_FLOOR_SAG_STEP_OVER"));
		}
		if (Report.NetHemRatchetRiseMm > FMath::Max(Config.MaxAllowedNetHemRiseMm, 1.0f) ||
			(Config.MaxAllowedAnteriorHemRiseMm > 0.0f && Report.AnteriorSectorNetHemRiseMm > Config.MaxAllowedAnteriorHemRiseMm))
		{
			Report.FailureCodes.AddUnique(TEXT("GARMENT_STRIDE_HEM_RIDEUP_RATCHET"));
		}
		if (bAuditedHemGirthForSkirt &&
			Config.MinAllowedHemGirthToStrideRatio > 0.0f &&
			Report.HemGirthToStrideEnvelopeRatio < Config.MinAllowedHemGirthToStrideRatio)
		{
			Report.FailureCodes.AddUnique(TEXT("GARMENT_HEM_GIRTH_TOO_NARROW_FOR_STRIDE"));
		}
		if (!Report.bDetectedBifurcatedTrousers &&
			(Report.MinLateBellWidthRetentionRatio < Config.MinAllowedBellWidthRetentionRatio ||
			 Report.PeakShinWrapArcFraction > Config.MaxAllowedShinWrapArcFraction))
		{
			Report.FailureCodes.AddUnique(TEXT("GARMENT_LOWER_LEG_WRAP_COLLAPSE"));
		}
		if (Report.PeakLowerLegTunnelingVertexCount >= 4)
		{
			Report.FailureCodes.AddUnique(TEXT("GARMENT_FOOT_OR_SHIN_HEM_TUNNELING"));
		}
		if (Config.MaxAllowedWalkWaistPouchMm > 0.0f && Report.PeakWalkWaistPouchBulgeMm > Config.MaxAllowedWalkWaistPouchMm)
		{
			Report.FailureCodes.AddUnique(TEXT("GARMENT_WALK_WAIST_POUCH_BUCKLE"));
		}

		// Sort and trim TopOffenders to worst 8
		Report.TopOffenders.Sort([](const FOpticsVertexOffender& A, const FOpticsVertexOffender& B)
		{
			return A.SeverityMm > B.SeverityMm;
		});
		if (Report.TopOffenders.Num() > 8)
		{
			Report.TopOffenders.SetNum(8);
		}

		Report.bPassed = (Report.FailureCodes.Num() == 0);
		Report.FailureCode = Report.bPassed ? TEXT("NONE") : Report.FailureCodes[0];
		Report.Play = PlayStepper.GetStats();
		ApplyPlayStepVerdict(Report.Play, Report.bPassed, Report.FailureCode, Report.FailureCodes);

		if (!Config.OptionalDiagnosticStripPngPath.IsEmpty() && bCapturedSnap[2])
		{
			for (int32 s = 0; s < 2; ++s)
			{
				if (!bCapturedSnap[s])
				{
					SnapBodyPos[s] = SnapBodyPos[2];
					SnapGarmentPos[s] = SnapGarmentPos[2];
				}
			}

			// Frame lower body + full skirt vertically from floor - 6 cm up to upper hip/waist
			FBox LowerViewBox(ForceInit);
			const double MaxViewZ = Report.DetectedFloorZCm + FMath::Max(110.0, (GarmentMaxZ - Report.DetectedFloorZCm) * 0.80);
			for (int32 v = 0; v < SnapGarmentPos[2].Num(); ++v)
			{
				if (!OuterGarmentMask[v] || SnapGarmentPos[2][v].ContainsNaN()) continue;
				const FVector P(SnapGarmentPos[2][v]);
				if (FVector::DotProduct(P, CharUp) <= MaxViewZ) LowerViewBox += P;
			}
			for (const int32 bv : LowerLegAndFootBodyVerts)
			{
				if (SnapBodyPos[2].IsValidIndex(bv) && !SnapBodyPos[2][bv].ContainsNaN())
				{
					LowerViewBox += FVector(SnapBodyPos[2][bv]);
				}
			}
			if (!LowerViewBox.IsValid)
			{
				LowerViewBox += FVector(0.0, 0.0, Report.DetectedFloorZCm);
				LowerViewBox += FVector(0.0, 0.0, Report.DetectedFloorZCm + 100.0);
			}
			const FVector ViewCenter = LowerViewBox.GetCenter();
			const double HalfSpan = FMath::Max(LowerViewBox.GetExtent().GetMax() * 1.16, 32.0);

			if (ComposeStrideRatchetStripPng(
				Config.OptionalDiagnosticStripPngPath,
				Config.StripResolution,
				Report,
				SnapBodyPos,
				RawBodySurf.Indices,
				BodySkinMask,
				SnapGarmentPos,
				RawGarmentSurf.Indices,
				OuterGarmentMask,
				HemVertices,
				BaselineHemAbsZ,
				ViewCenter,
				HalfSpan,
				CharLeft,
				CharUp,
				CharFwd))
			{
				Report.DiagnosticStripPngPath = Config.OptionalDiagnosticStripPngPath;
			}
		}

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — StrideRatchet] %s (%s) Body=%s Garment=%s Anim=%s Checkpoints=%d Substeps=%d LiveCloth=%d GpuVram=%d PieHitch=%d RealPlay=%d FloorZ=%.1fcm BaseHem=%.1fcm(W=%.1fcm,Girth=%.1fcm,GirthRatio=%.2f) NetRise=%.1fmm(Ant=%.1fmm) Slope=%.1fmm/s FloorSag=%.1fmm LateBellRet=%.2f ShinWrap=%.2f TunnelVerts=%d WaistPouch=%.1fmm"),
			Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
			*Report.FailureCode,
			*Report.BodyTargetName,
			*Report.GarmentTargetName,
			*Report.AnimationName,
			Report.EvaluatedCheckpointCount,
			Report.TotalSimulatedSubsteps,
			Report.bSteppedLiveClothSimulation ? 1 : 0,
			Report.bUsedGpuVramCheckpoints ? 1 : 0,
			Report.bUsedPieHitchProfile ? 1 : 0,
			Report.Play.bSteppedRealPlay ? 1 : 0,
			Report.DetectedFloorZCm,
			Report.BaselineHemMeanAboveFloorCm,
			Report.BaselineHemLateralWidthCm,
			Report.MeasuredHemCircumferenceCm,
			Report.HemGirthToStrideEnvelopeRatio,
			Report.NetHemRatchetRiseMm,
			Report.AnteriorSectorNetHemRiseMm,
			Report.HemElevationSlopeMmPerSec,
			Report.WorstFloorSubmergenceMm,
			Report.MinLateBellWidthRetentionRatio,
			Report.PeakShinWrapArcFraction,
			Report.PeakLowerLegTunnelingVertexCount,
			Report.PeakWalkWaistPouchBulgeMm);

		FinalizeJsonAndReturn(true);
		return Report;
	}
}

#endif // ADO_WITH_STRIDE_RATCHET_OPTICS

// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ UPhysicsAsset Collider-vs-Skin & Motion Envelope Optics Lens
// (ZERO UHT macros, vendor-safe via ADO_NS / ADO_API).

#include "ADO/ADO_PhysicsAssetOptics.h"

#if ADO_WITH_PHYSICS_ASSET_OPTICS

#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "Animation/AnimAttributes.h"
#include "Animation/AnimComposite.h"
#include "Animation/AnimCurveTypes.h"
#include "Animation/AnimationPoseData.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimSequenceBase.h"
#include "Animation/AnimStreamable.h"
#include "Animation/AttributesRuntime.h"
#include "Animation/MorphTarget.h"
#include "Animation/Skeleton.h"
#include "AnimationRuntime.h"
#include "BoneContainer.h"
#include "BonePose.h"
#include "ClothCollisionSource.h"
#include "ClothingAsset.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkinnedAsset.h"
#include "Engine/SkinnedAssetCommon.h"
#include "Engine/StaticMesh.h"
#include "HAL/FileManager.h"
#include "Misc/App.h"
#include "Misc/MemStack.h"
#include "Misc/Paths.h"
#include "PhysicsEngine/BoxElem.h"
#include "PhysicsEngine/ConvexElem.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "PhysicsEngine/SkeletalBodySetup.h"
#include "PhysicsEngine/SphereElem.h"
#include "PhysicsEngine/SphylElem.h"
#include "PhysicsEngine/TaperedCapsuleElem.h"
#include "RHI.h"
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "Rendering/SkinWeightVertexBuffer.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "StaticMeshResources.h"

#if WITH_EDITOR
	#include "MeshDescription.h"
	#include "Rendering/SkeletalMeshLODModel.h"
	#include "Rendering/SkeletalMeshModel.h"
	#include "SkeletalMeshAttributes.h"
	#include "StaticMeshAttributes.h"
#endif

namespace ADO_NS
{
	namespace PhysicsAssetOpticsInternal
	{
		struct FBoneWeightPair
		{
			int32 BoneIndex = INDEX_NONE;
			float Weight = 0.0f;
		};

		struct FExtractedSurfaceMesh
		{
			bool bValid = false;
			bool bFromRenderData = false;
			int32 ActiveLOD = 0;
			TArray<FVector3f> RestPositions;
			TArray<FVector3f> RestVertexNormals;
			TArray<uint32> Indices;
			TArray<bool> ValidVertexMask;
			TArray<TArray<FBoneWeightPair, TInlineAllocator<8>>> Influences;
		};

		enum class EColliderShapeKind : uint8
		{
			Sphere = 0,
			Sphyl,
			TaperedCapsule,
			Box,
			Convex
		};

		struct FColliderPrimitiveInstance
		{
			EColliderShapeKind Kind = EColliderShapeKind::Sphyl;
			FString PrimitiveTypeName;
			int32 PrimitiveIndex = 0;
			int32 BoneIndex = INDEX_NONE;
			FName BoneName;
			FString SourceAssetName;
			bool bIsCompanion = false;

			// Evaluated in current frame component space
			FTransform ElemCS = FTransform::Identity;
			FVector CenterCS = FVector::ZeroVector;
			FVector P0CS = FVector::ZeroVector;   // +HalfLen * ZAxis (Radius0)
			FVector P1CS = FVector::ZeroVector;   // -HalfLen * ZAxis (Radius1)
			FVector AxisCS = FVector::UpVector;
			float Radius0 = 0.0f;
			float Radius1 = 0.0f;
			float CylinderLength = 0.0f;
			FVector BoxHalfExtents = FVector::ZeroVector;
			TArray<FVector> ConvexVertsCS;
			TArray<int32> ConvexIndices;
			FBox BoundsCS = FBox(ForceInit);

			// Deterministic surface sample points in current frame component space
			TArray<FVector> SurfaceSamplesCS;
		};

		struct FMeshTri
		{
			FVector P0, P1, P2;
			FVector N0, N1, N2;
			FVector FaceNorm;
		};

		struct FOpenBorderEdge
		{
			FVector A;
			FVector B;
			FVector OutHoleDir;
		};

		struct FSurfaceTriGrid
		{
			float CellSizeCm = 3.0f;
			TArray<FMeshTri> Tris;
			TMap<FIntVector, TArray<int32>> Grid;
			TArray<int32> OversizedTris;
			TArray<FOpenBorderEdge> OpenEdges;
			TMap<FIntVector, TArray<int32>> OpenEdgeGrid;
			FBox Bounds = FBox(ForceInit);
		};

		static FIntVector QuantizeCell(const FVector& P, float CellSize)
		{
			const float Inv = 1.0f / FMath::Max(CellSize, 1.0e-3f);
			return FIntVector(
				FMath::FloorToInt32(static_cast<float>(P.X) * Inv),
				FMath::FloorToInt32(static_cast<float>(P.Y) * Inv),
				FMath::FloorToInt32(static_cast<float>(P.Z) * Inv));
		}

		static TArray<FString> TokenizeName(const FName Name)
		{
			const FString Raw = Name.ToString();
			TArray<FString> Tokens;
			FString Cur;
			for (int32 i = 0; i < Raw.Len(); ++i)
			{
				const TCHAR Ch = Raw[i];
				if (!FChar::IsAlnum(Ch))
				{
					if (!Cur.IsEmpty()) { Tokens.Add(Cur.ToLower()); Cur.Reset(); }
					continue;
				}
				if (!Cur.IsEmpty() && FChar::IsUpper(Ch) && FChar::IsLower(Raw[i - 1]))
				{
					Tokens.Add(Cur.ToLower());
					Cur.Reset();
				}
				Cur.AppendChar(Ch);
			}
			if (!Cur.IsEmpty()) Tokens.Add(Cur.ToLower());
			return Tokens;
		}

		static bool HasAnyToken(const TArray<FString>& Toks, std::initializer_list<const TCHAR*> Targets)
		{
			for (const FString& Tok : Toks)
			{
				for (const TCHAR* Tgt : Targets)
				{
					if (Tok == Tgt) return true;
				}
			}
			return false;
		}

		// Matches exact tokens OR tokens with trailing digit suffixes (e.g. "Spine1", "spine01", "CC_Base_Spine01").
		static bool HasAnyStemToken(const TArray<FString>& Toks, std::initializer_list<const TCHAR*> Targets)
		{
			for (const FString& Tok : Toks)
			{
				for (const TCHAR* Tgt : Targets)
				{
					const int32 TgtLen = FCString::Strlen(Tgt);
					if (Tok.Len() < TgtLen || !Tok.StartsWith(Tgt)) continue;
					bool bSuffixAllDigits = true;
					for (int32 i = TgtLen; i < Tok.Len(); ++i)
					{
						if (!FChar::IsDigit(Tok[i]))
						{
							bSuffixAllDigits = false;
							break;
						}
					}
					if (bSuffixAllDigits) return true;
				}
			}
			return false;
		}

		static bool IsHelperBoneName(const FName BoneName)
		{
			const FString Low = BoneName.ToString().ToLower();
			const TArray<FString> Toks = TokenizeName(BoneName);
			return Low.Contains(TEXT("ik_")) || Low.StartsWith(TEXT("ik")) ||
				Low.StartsWith(TEXT("vb ")) || Low.StartsWith(TEXT("vb_")) ||
				Low.Contains(TEXT("twist")) || Low.Contains(TEXT("corrective")) ||
				Low.Contains(TEXT("pectoral")) || Low.Contains(TEXT("breast")) ||
				Low.Contains(TEXT("latissimus")) ||
				HasAnyToken(Toks, { TEXT("vb"), TEXT("ik"), TEXT("twist"), TEXT("corrective"), TEXT("fwd"), TEXT("bck"), TEXT("in"), TEXT("out"), TEXT("pec"), TEXT("pectoral"), TEXT("pectoralis"), TEXT("breast"), TEXT("latissimus") });
		}

		static void DeriveSkeletonAxes(
			const FReferenceSkeleton& RefSkel,
			const TArray<FTransform>& RefCS,
			FVector& OutUp,
			FVector& OutLeft,
			FVector& OutFwd)
		{
			OutUp = FVector(0.0, 0.0, 1.0);
			OutLeft = FVector(1.0, 0.0, 0.0);
			OutFwd = FVector(0.0, 1.0, 0.0);

			const int32 NumRaw = FMath::Min(RefSkel.GetRawBoneNum(), RefCS.Num());
			int32 PelvisIdx = INDEX_NONE;
			int32 SpineTopIdx = INDEX_NONE;
			int32 BestSpineDepth = -1;
			int32 ArmLIdx = INDEX_NONE, ArmRIdx = INDEX_NONE;
			int32 ThighLIdx = INDEX_NONE, ThighRIdx = INDEX_NONE;
			int32 BestArmLDepth = MAX_int32, BestArmRDepth = MAX_int32;
			int32 BestThighLDepth = MAX_int32, BestThighRDepth = MAX_int32;

			TArray<int32> Depths;
			Depths.Init(0, NumRaw);
			for (int32 b = 0; b < NumRaw; ++b)
			{
				const int32 P = RefSkel.GetRawParentIndex(b);
				Depths[b] = (P != INDEX_NONE && P < b) ? (Depths[P] + 1) : 0;
			}

			for (int32 b = 0; b < NumRaw; ++b)
			{
				const FName BName = RefSkel.GetBoneName(b);
				if (IsHelperBoneName(BName)) continue;
				const FString Low = BName.ToString().ToLower();
				const TArray<FString> Toks = TokenizeName(BName);

				if (PelvisIdx == INDEX_NONE && (HasAnyToken(Toks, { TEXT("pelvis"), TEXT("hips") }) || Low == TEXT("pelvis") || Low == TEXT("hips")))
				{
					PelvisIdx = b;
				}
				if (Low.Contains(TEXT("spine")) || Low.Contains(TEXT("chest")) || Low == TEXT("neck_01") || Low == TEXT("neck") || Low == TEXT("head"))
				{
					if (Depths[b] > BestSpineDepth)
					{
						BestSpineDepth = Depths[b];
						SpineTopIdx = b;
					}
				}
				int32 Side = 0;
				for (int32 i = Toks.Num() - 1; i >= 0; --i)
				{
					if (Toks[i] == TEXT("l") || Toks[i] == TEXT("left") || Toks[i] == TEXT("lf")) { Side = -1; break; }
					if (Toks[i] == TEXT("r") || Toks[i] == TEXT("right") || Toks[i] == TEXT("rt")) { Side = +1; break; }
				}
				const bool bIsUpperArm = (HasAnyToken(Toks, { TEXT("upperarm"), TEXT("arm"), TEXT("humerus") }) || Low.Contains(TEXT("upperarm"))) &&
					!HasAnyToken(Toks, { TEXT("lower"), TEXT("fore"), TEXT("lowerarm"), TEXT("forearm"), TEXT("hand"), TEXT("wrist") }) &&
					!Low.Contains(TEXT("lowerarm")) && !Low.Contains(TEXT("forearm"));
				if (bIsUpperArm && Side < 0 && Depths[b] < BestArmLDepth) { BestArmLDepth = Depths[b]; ArmLIdx = b; }
				if (bIsUpperArm && Side > 0 && Depths[b] < BestArmRDepth) { BestArmRDepth = Depths[b]; ArmRIdx = b; }

				const bool bIsThigh = HasAnyToken(Toks, { TEXT("thigh"), TEXT("upleg"), TEXT("upperleg"), TEXT("femur") }) ||
					Low.Contains(TEXT("thigh")) || Low.Contains(TEXT("upleg")) || Low.Contains(TEXT("upperleg")) ||
					(HasAnyToken(Toks, { TEXT("leg") }) && HasAnyToken(Toks, { TEXT("upper"), TEXT("up") }));
				if (bIsThigh && Side < 0 && Depths[b] < BestThighLDepth) { BestThighLDepth = Depths[b]; ThighLIdx = b; }
				if (bIsThigh && Side > 0 && Depths[b] < BestThighRDepth) { BestThighRDepth = Depths[b]; ThighRIdx = b; }
			}

			if (PelvisIdx != INDEX_NONE && SpineTopIdx != INDEX_NONE)
			{
				const FVector UpV = RefCS[SpineTopIdx].GetLocation() - RefCS[PelvisIdx].GetLocation();
				if (UpV.SizeSquared() > 1.0) OutUp = UpV.GetSafeNormal();
			}
			FVector RawLeft = FVector::ZeroVector;
			if (ArmLIdx != INDEX_NONE && ArmRIdx != INDEX_NONE)
			{
				RawLeft = RefCS[ArmLIdx].GetLocation() - RefCS[ArmRIdx].GetLocation();
			}
			else if (ThighLIdx != INDEX_NONE && ThighRIdx != INDEX_NONE)
			{
				RawLeft = RefCS[ThighLIdx].GetLocation() - RefCS[ThighRIdx].GetLocation();
			}
			RawLeft -= OutUp * FVector::DotProduct(RawLeft, OutUp);
			if (RawLeft.SizeSquared() > 1.0)
			{
				OutLeft = RawLeft.GetSafeNormal();
				// UE left-handed frame: Cross(Up, Left) = +Y anterior forward
				const FVector FwdV = FVector::CrossProduct(OutUp, OutLeft);
				if (FwdV.SizeSquared() > 1.0e-4) OutFwd = FwdV.GetSafeNormal();
			}
			else
			{
				const FVector RefSide = (FMath::Abs(OutUp.X) < 0.9) ? FVector(1.0, 0.0, 0.0) : FVector(0.0, 1.0, 0.0);
				OutLeft = (RefSide - OutUp * FVector::DotProduct(RefSide, OutUp)).GetSafeNormal();
				OutFwd = FVector::CrossProduct(OutUp, OutLeft).GetSafeNormal();
			}
		}

		static FExtractedSurfaceMesh ExtractSurfaceMesh(USkinnedAsset* SkinnedAsset, int32 RequestedLod, bool bRequireSkinWeights = true)
		{
			FExtractedSurfaceMesh Out;
			if (!SkinnedAsset) return Out;

			const FReferenceSkeleton& RefSkel = SkinnedAsset->GetRefSkeleton();
			const int32 NumBones = RefSkel.GetNum();
			if (bRequireSkinWeights && NumBones <= 0) return Out;

			const FSkeletalMeshRenderData* RD = SkinnedAsset->GetResourceForRendering();
			if (RD && RD->LODRenderData.Num() > 0)
			{
				const int32 SafeLod = FMath::Clamp(RequestedLod, 0, RD->LODRenderData.Num() - 1);
				const FSkeletalMeshLODRenderData& LodRD = RD->LODRenderData[SafeLod];
				const FPositionVertexBuffer& PosVB = LodRD.StaticVertexBuffers.PositionVertexBuffer;
				const FStaticMeshVertexBuffer& SMVB = LodRD.StaticVertexBuffers.StaticMeshVertexBuffer;
				const uint32 NumVerts = PosVB.GetNumVertices();
				const bool bCanReadCpuPos = (!FPlatformProperties::RequiresCookedData() || PosVB.GetAllowCPUAccess());
				const FRawStaticIndexBuffer16or32Interface* IB = LodRD.MultiSizeIndexContainer.IsIndexBufferValid()
					? LodRD.MultiSizeIndexContainer.GetIndexBuffer()
					: nullptr;
				const uint32 NumIdx = IB ? static_cast<uint32>(IB->Num()) : 0u;
				const uint32 ElemBytes = (IB && LodRD.MultiSizeIndexContainer.GetDataTypeSize() > 0)
					? static_cast<uint32>(LodRD.MultiSizeIndexContainer.GetDataTypeSize())
					: 2u;
				const bool bCanReadIB = (IB != nullptr && NumIdx >= 3u && IB->GetResourceDataSize() >= static_cast<SIZE_T>(NumIdx) * ElemBytes);

				if (bCanReadCpuPos && NumVerts > 0 && bCanReadIB)
				{
					TArray<FVector3f> TempPos;
					TArray<FVector3f> TempNorm;
					TempPos.SetNumUninitialized(NumVerts);
					TempNorm.Init(FVector3f::ZeroVector, NumVerts);
					const bool bCanReadSMVB = (SMVB.GetNumVertices() == NumVerts) && (!FPlatformProperties::RequiresCookedData() || SMVB.GetAllowCPUAccess());
					for (uint32 v = 0; v < NumVerts; ++v)
					{
						TempPos[v] = PosVB.VertexPosition(v);
						if (bCanReadSMVB)
						{
							const FVector4f TZ = SMVB.VertexTangentZ(v);
							const FVector3f N(TZ.X, TZ.Y, TZ.Z);
							if (!N.ContainsNaN() && N.SizeSquared() > 1.0e-6f)
							{
								TempNorm[v] = N.GetSafeNormal();
							}
						}
					}

					TArray<bool> TempValid;
					TempValid.Init(false, NumVerts);
					TArray<uint32> TempIndices;
					TempIndices.Reserve(NumIdx);
					for (const FSkelMeshRenderSection& Sec : LodRD.RenderSections)
					{
						if (Sec.bDisabled || Sec.NumTriangles == 0) continue;
						const uint32 BaseI = Sec.BaseIndex;
						const uint32 CountI = Sec.NumTriangles * 3u;
						if (BaseI + CountI > NumIdx) continue;
						for (uint32 k = 0; k < CountI; k += 3u)
						{
							const uint32 i0 = IB->Get(BaseI + k);
							const uint32 i1 = IB->Get(BaseI + k + 1u);
							const uint32 i2 = IB->Get(BaseI + k + 2u);
							if (i0 < NumVerts && i1 < NumVerts && i2 < NumVerts)
							{
								TempIndices.Add(i0);
								TempIndices.Add(i1);
								TempIndices.Add(i2);
								TempValid[i0] = true;
								TempValid[i1] = true;
								TempValid[i2] = true;
							}
						}
					}

					TArray<TArray<FBoneWeightPair, TInlineAllocator<8>>> TempInf;
					TempInf.SetNum(NumVerts);
					int32 PositiveSkinVertCount = 0;
					const FSkinWeightVertexBuffer* SW = &LodRD.SkinWeightVertexBuffer;
					const FSkinWeightDataVertexBuffer* DataVB = SW ? SW->GetDataVertexBuffer() : nullptr;
					const FSkinWeightLookupVertexBuffer* LookupVB = SW ? SW->GetLookupVertexBuffer() : nullptr;
					const bool bCanReadSW = SW
						&& SW->GetNumVertices() == NumVerts
						&& DataVB
						&& DataVB->GetNumBoneWeights() > 0
						&& DataVB->GetWeightData() != nullptr
						&& (!FPlatformProperties::RequiresCookedData() || SW->GetNeedsCPUAccess())
						&& (!SW->GetVariableBonesPerVertex() || (LookupVB && LookupVB->GetNumVertices() == NumVerts && LookupVB->GetLookupData() != nullptr));
					if (bCanReadSW)
					{
						for (const FSkelMeshRenderSection& Sec : LodRD.RenderSections)
						{
							if (Sec.bDisabled || Sec.NumVertices == 0) continue;
							const uint32 EndV = FMath::Min(Sec.BaseVertexIndex + Sec.NumVertices, NumVerts);
							for (uint32 v = Sec.BaseVertexIndex; v < EndV; ++v)
							{
								uint32 VertWeightOffset = 0u;
								uint32 VertInfCount = 0u;
								SW->GetVertexInfluenceOffsetCount(v, VertWeightOffset, VertInfCount);
								float SumW = 0.0f;
								for (uint32 inf = 0u; inf < VertInfCount; ++inf)
								{
									const uint16 RawW = DataVB->GetBoneWeight(VertWeightOffset, VertInfCount, inf);
									if (RawW == 0u) continue;
									const uint32 SecBoneIdx = DataVB->GetBoneIndex(VertWeightOffset, VertInfCount, inf);
									if (Sec.BoneMap.IsValidIndex(static_cast<int32>(SecBoneIdx)))
									{
										const int32 RefBoneIdx = static_cast<int32>(Sec.BoneMap[SecBoneIdx]);
										if (RefBoneIdx >= 0 && RefBoneIdx < NumBones)
										{
											const float W = static_cast<float>(RawW) / 65535.0f;
											SumW += W;
											bool bMerged = false;
											for (FBoneWeightPair& Ex : TempInf[v])
											{
												if (Ex.BoneIndex == RefBoneIdx) { Ex.Weight += W; bMerged = true; break; }
											}
											if (!bMerged) TempInf[v].Add({ RefBoneIdx, W });
										}
									}
								}
								if (SumW > 1.0e-4f)
								{
									++PositiveSkinVertCount;
									TempInf[v].Sort([](const FBoneWeightPair& A, const FBoneWeightPair& B) { return A.Weight > B.Weight; });
								}
							}
						}
					}

					// Require readable positive skin weights on body targets so Steps 4/6/7 never silently run against frozen rest-pose skin!
					if ((!bRequireSkinWeights || PositiveSkinVertCount > 0) && TempIndices.Num() >= 3)
					{
						Out.bValid = true;
						Out.bFromRenderData = true;
						Out.ActiveLOD = SafeLod;
						Out.RestPositions = MoveTemp(TempPos);
						Out.RestVertexNormals = MoveTemp(TempNorm);
						Out.Indices = MoveTemp(TempIndices);
						Out.ValidVertexMask = MoveTemp(TempValid);
						Out.Influences = MoveTemp(TempInf);
						return Out;
					}
				}
			}

#if WITH_EDITOR
			if (const USkeletalMesh* SkelMesh = Cast<USkeletalMesh>(SkinnedAsset))
			{
				const int32 SafeLod = FMath::Clamp(RequestedLod, 0, FMath::Max(0, SkelMesh->GetLODNum() - 1));
				if (SkelMesh->IsValidLODIndex(SafeLod) && SkelMesh->HasMeshDescription(SafeLod))
				{
					if (const FMeshDescription* MD = SkelMesh->GetMeshDescription(SafeLod); MD && !MD->IsEmpty())
					{
						FSkeletalMeshConstAttributes Attrs(*MD);
						const TVertexAttributesConstRef<FVector3f> VPos = MD->GetVertexPositions();
						const FSkinWeightsVertexAttributesConstRef VSW = Attrs.GetVertexSkinWeights();
						const TVertexInstanceAttributesConstRef<FVector3f> INorm = Attrs.GetVertexInstanceNormals();
						const int32 MaxVID = MD->Vertices().GetArraySize();

						Out.ActiveLOD = SafeLod;
						Out.RestPositions.Init(FVector3f::ZeroVector, MaxVID);
						Out.RestVertexNormals.Init(FVector3f::ZeroVector, MaxVID);
						Out.ValidVertexMask.Init(false, MaxVID);
						Out.Influences.SetNum(MaxVID);

						int32 EditorPositiveSkinVertCount = 0;
						for (const FVertexID VID : MD->Vertices().GetElementIDs())
						{
							const int32 VIdx = VID.GetValue();
							Out.RestPositions[VIdx] = VPos[VID];
							if (INorm.IsValid())
							{
								FVector3f NSum = FVector3f::ZeroVector;
								for (const FVertexInstanceID VIID : MD->GetVertexVertexInstanceIDs(VID))
								{
									if (!INorm[VIID].ContainsNaN()) NSum += INorm[VIID];
								}
								if (NSum.Normalize()) Out.RestVertexNormals[VIdx] = NSum;
							}
							if (VSW.IsValid())
							{
								const FVertexBoneWeightsConst BW = VSW.Get(VID);
								float SumW = 0.0f;
								for (int32 i = 0; i < BW.Num(); ++i)
								{
									const int32 BIdx = static_cast<int32>(BW[i].GetBoneIndex());
									const float W = BW[i].GetWeight();
									if (BIdx >= 0 && BIdx < NumBones && W > 1.0e-5f)
									{
										Out.Influences[VIdx].Add({ BIdx, W });
										SumW += W;
									}
								}
								if (SumW > 1.0e-4f)
								{
									++EditorPositiveSkinVertCount;
									Out.Influences[VIdx].Sort([](const FBoneWeightPair& A, const FBoneWeightPair& B) { return A.Weight > B.Weight; });
								}
							}
						}

						Out.Indices.Reserve(MD->Triangles().Num() * 3);
						for (const FTriangleID TID : MD->Triangles().GetElementIDs())
						{
							const TArrayView<const FVertexInstanceID> TI = MD->GetTriangleVertexInstances(TID);
							if (TI.Num() < 3) continue;
							const uint32 v0 = static_cast<uint32>(MD->GetVertexInstanceVertex(TI[0]).GetValue());
							const uint32 v1 = static_cast<uint32>(MD->GetVertexInstanceVertex(TI[1]).GetValue());
							const uint32 v2 = static_cast<uint32>(MD->GetVertexInstanceVertex(TI[2]).GetValue());
							if (v0 < static_cast<uint32>(MaxVID) && v1 < static_cast<uint32>(MaxVID) && v2 < static_cast<uint32>(MaxVID))
							{
								Out.Indices.Add(v0);
								Out.Indices.Add(v1);
								Out.Indices.Add(v2);
								Out.ValidVertexMask[v0] = true;
								Out.ValidVertexMask[v1] = true;
								Out.ValidVertexMask[v2] = true;
							}
						}
						// Require positive skin weights on body targets (matching RenderData path so Steps 4/6/7 never evaluate frozen rest skin).
						Out.bValid = (Out.Indices.Num() >= 3 && (!bRequireSkinWeights || EditorPositiveSkinVertCount > 0));
					}
				}
			}
#endif
			return Out;
		}

		static bool ApplyActiveComponentMorphTargetsToMesh(
			const USkeletalMeshComponent* SkelComp,
			const USkeletalMesh* SkelMesh,
			FExtractedSurfaceMesh& InOutMesh)
		{
			if (!SkelComp || !SkelMesh || InOutMesh.RestPositions.Num() == 0)
			{
				return false;
			}

			TMap<FName, float> EffectiveWeightsByName;
			for (const auto& ActiveKV : SkelComp->ActiveMorphTargets)
			{
				const UMorphTarget* MT = ActiveKV.Key;
				const int32 WeightIdx = ActiveKV.Value;
				if (MT && SkelComp->MorphTargetWeights.IsValidIndex(WeightIdx))
				{
					const float W = SkelComp->MorphTargetWeights[WeightIdx];
					if (FMath::IsFinite(W) && !FMath::IsNearlyZero(W, 1.0e-4f))
					{
						EffectiveWeightsByName.Add(MT->GetFName(), W);
					}
				}
			}
			for (const auto& CurveKV : SkelComp->GetMorphTargetCurves())
			{
				if (!FMath::IsFinite(CurveKV.Value) || FMath::IsNearlyZero(CurveKV.Value, 1.0e-4f))
				{
					EffectiveWeightsByName.Remove(CurveKV.Key);
				}
				else
				{
					EffectiveWeightsByName.Add(CurveKV.Key, CurveKV.Value);
				}
			}
			if (EffectiveWeightsByName.Num() == 0)
			{
				return false;
			}

			bool bAppliedAny = false;
			const int32 NumVerts = InOutMesh.RestPositions.Num();
			const bool bHasNormals = (InOutMesh.RestVertexNormals.Num() == NumVerts);

			if (InOutMesh.bFromRenderData)
			{
				for (const auto& KV : EffectiveWeightsByName)
				{
					const UMorphTarget* MT = SkelMesh->FindMorphTarget(KV.Key);
					if (!MT || !MT->HasDataForLOD(InOutMesh.ActiveLOD))
					{
						continue;
					}
					const float W = KV.Value;
					for (FMorphTargetDeltaIterator It = MT->GetDeltaIteratorForLOD(InOutMesh.ActiveLOD); !It.AtEnd(); ++It)
					{
						const FMorphTargetDelta& Delta = *It;
						const int32 VIdx = static_cast<int32>(Delta.SourceIdx);
						if (InOutMesh.RestPositions.IsValidIndex(VIdx) && !Delta.PositionDelta.ContainsNaN())
						{
							InOutMesh.RestPositions[VIdx] += Delta.PositionDelta * W;
							if (bHasNormals && !Delta.TangentZDelta.ContainsNaN())
							{
								InOutMesh.RestVertexNormals[VIdx] += Delta.TangentZDelta * W;
							}
							bAppliedAny = true;
						}
					}
				}
#if WITH_EDITOR
				// Fallback when morph deltas exist in LOD0 FMeshDescription but UMorphTarget hasn't been rebuilt:
				// translate RenderData vertex indices -> FVertexID strictly via LOD0 MeshToImportVertexMap!
				if (!bAppliedAny && InOutMesh.ActiveLOD == 0 && SkelMesh->IsValidLODIndex(0) && SkelMesh->HasMeshDescription(0))
				{
					const FSkeletalMeshModel* ImpModel = SkelMesh->GetImportedModel();
					const TArray<int32>* RenderToImport = (ImpModel && ImpModel->LODModels.Num() > 0 &&
						ImpModel->LODModels[0].MeshToImportVertexMap.Num() == NumVerts)
						? &ImpModel->LODModels[0].MeshToImportVertexMap
						: nullptr;
					if (RenderToImport)
					{
						if (const FMeshDescription* MD = SkelMesh->GetMeshDescription(0); MD && !MD->IsEmpty())
						{
							FSkeletalMeshConstAttributes Attrs(*MD);
							for (const auto& KV : EffectiveWeightsByName)
							{
								if (!Attrs.HasMorphTargetPositionsAttribute(KV.Key)) continue;
								const TVertexAttributesConstRef<FVector3f> MorphPos = Attrs.GetVertexMorphPositionDelta(KV.Key);
								if (!MorphPos.IsValid()) continue;
								const float W = KV.Value;
								for (int32 rv = 0; rv < NumVerts; ++rv)
								{
									const FVertexID VID((*RenderToImport)[rv]);
									if (!MD->IsVertexValid(VID)) continue;
									const FVector3f D = MorphPos[VID];
									if (!D.ContainsNaN() && !D.IsNearlyZero(1.0e-5f))
									{
										InOutMesh.RestPositions[rv] += D * W;
										bAppliedAny = true;
									}
								}
							}
						}
					}
				}
#endif
			}
			else
			{
#if WITH_EDITOR
				if (SkelMesh->IsValidLODIndex(InOutMesh.ActiveLOD) && SkelMesh->HasMeshDescription(InOutMesh.ActiveLOD))
				{
					if (const FMeshDescription* MD = SkelMesh->GetMeshDescription(InOutMesh.ActiveLOD); MD && !MD->IsEmpty())
					{
						FSkeletalMeshConstAttributes Attrs(*MD);
						for (const auto& KV : EffectiveWeightsByName)
						{
							if (!Attrs.HasMorphTargetPositionsAttribute(KV.Key)) continue;
							const TVertexAttributesConstRef<FVector3f> MorphPos = Attrs.GetVertexMorphPositionDelta(KV.Key);
							if (!MorphPos.IsValid()) continue;
							const float W = KV.Value;
							for (const FVertexID VID : MD->Vertices().GetElementIDs())
							{
								const int32 VIdx = VID.GetValue();
								const FVector3f D = MorphPos[VID];
								if (InOutMesh.RestPositions.IsValidIndex(VIdx) && !D.ContainsNaN() && !D.IsNearlyZero(1.0e-5f))
								{
									InOutMesh.RestPositions[VIdx] += D * W;
									bAppliedAny = true;
								}
							}
						}
					}
				}
				// Fallback when InOutMesh came from LOD0 FMeshDescription and deltas live on UMorphTarget:
				// map RenderData SourceIdx -> FVertexID via LOD0 MeshToImportVertexMap with per-morph dedup across UV splits!
				if (!bAppliedAny && InOutMesh.ActiveLOD == 0)
				{
					const FSkeletalMeshModel* ImpModel = SkelMesh->GetImportedModel();
					const TArray<int32>* RenderToImport = (ImpModel && ImpModel->LODModels.Num() > 0 &&
						ImpModel->LODModels[0].MeshToImportVertexMap.Num() > 0)
						? &ImpModel->LODModels[0].MeshToImportVertexMap
						: nullptr;
					if (RenderToImport)
					{
						for (const auto& KV : EffectiveWeightsByName)
						{
							const UMorphTarget* MT = SkelMesh->FindMorphTarget(KV.Key);
							if (!MT || !MT->HasDataForLOD(0)) continue;
							const float W = KV.Value;
							TBitArray<> AppliedImportVerts(false, NumVerts);
							for (FMorphTargetDeltaIterator It = MT->GetDeltaIteratorForLOD(0); !It.AtEnd(); ++It)
							{
								const FMorphTargetDelta& Delta = *It;
								const int32 RenderIdx = static_cast<int32>(Delta.SourceIdx);
								if (!RenderToImport->IsValidIndex(RenderIdx) || Delta.PositionDelta.ContainsNaN()) continue;
								const int32 ImportIdx = (*RenderToImport)[RenderIdx];
								if (InOutMesh.RestPositions.IsValidIndex(ImportIdx) && !AppliedImportVerts[ImportIdx])
								{
									InOutMesh.RestPositions[ImportIdx] += Delta.PositionDelta * W;
									AppliedImportVerts[ImportIdx] = true;
									bAppliedAny = true;
								}
							}
						}
					}
				}
#endif
			}

			if (bAppliedAny)
			{
				// Recompute smooth vertex normals from deformed triangles so SDF surface sign stays accurate over large morphs.
				InOutMesh.RestVertexNormals.Init(FVector3f::ZeroVector, NumVerts);
				for (int32 i = 0; i + 2 < InOutMesh.Indices.Num(); i += 3)
				{
					const uint32 i0 = InOutMesh.Indices[i], i1 = InOutMesh.Indices[i + 1], i2 = InOutMesh.Indices[i + 2];
					if (i0 >= static_cast<uint32>(NumVerts) || i1 >= static_cast<uint32>(NumVerts) || i2 >= static_cast<uint32>(NumVerts))
					{
						continue;
					}
					const FVector3f AreaN = FVector3f::CrossProduct(
						InOutMesh.RestPositions[i2] - InOutMesh.RestPositions[i0],
						InOutMesh.RestPositions[i1] - InOutMesh.RestPositions[i0]);
					if (!AreaN.ContainsNaN())
					{
						InOutMesh.RestVertexNormals[i0] += AreaN;
						InOutMesh.RestVertexNormals[i1] += AreaN;
						InOutMesh.RestVertexNormals[i2] += AreaN;
					}
				}
				for (int32 v = 0; v < NumVerts; ++v)
				{
					InOutMesh.RestVertexNormals[v] = InOutMesh.RestVertexNormals[v].GetSafeNormal();
				}
			}
			return bAppliedAny;
		}

		static bool TryExtractStaticMeshSurface(
			const UStaticMesh* StaticMesh,
			int32 RequestedLod,
			TArray<FVector3f>& OutPositions,
			TArray<FVector3f>& OutNormals,
			TArray<uint32>& OutIndices)
		{
			OutPositions.Reset();
			OutNormals.Reset();
			OutIndices.Reset();
			if (!StaticMesh) return false;

			if (const FStaticMeshRenderData* RD = StaticMesh->GetRenderData(); RD && RD->LODResources.Num() > 0)
			{
				const int32 SafeLod = FMath::Clamp(RequestedLod, 0, RD->LODResources.Num() - 1);
				const FStaticMeshLODResources& LodRes = RD->LODResources[SafeLod];
				const FPositionVertexBuffer& PosVB = LodRes.VertexBuffers.PositionVertexBuffer;
				const FStaticMeshVertexBuffer& SMVB = LodRes.VertexBuffers.StaticMeshVertexBuffer;
				const uint32 NumV = PosVB.GetNumVertices();
				const bool bCanReadPos = (!FPlatformProperties::RequiresCookedData() || PosVB.GetAllowCPUAccess());
				const FIndexArrayView IdxView = (!FPlatformProperties::RequiresCookedData() || LodRes.IndexBuffer.GetAllowCPUAccess())
					? LodRes.IndexBuffer.GetArrayView()
					: FIndexArrayView();
				if (bCanReadPos && NumV > 0 && IdxView.Num() >= 3)
				{
					OutPositions.SetNumUninitialized(NumV);
					OutNormals.Init(FVector3f::ZeroVector, NumV);
					const bool bCanReadNorm = (SMVB.GetNumVertices() == NumV) && (!FPlatformProperties::RequiresCookedData() || SMVB.GetAllowCPUAccess());
					for (uint32 v = 0; v < NumV; ++v)
					{
						OutPositions[v] = PosVB.VertexPosition(v);
						if (bCanReadNorm)
						{
							const FVector4f TZ = SMVB.VertexTangentZ(v);
							OutNormals[v] = FVector3f(TZ.X, TZ.Y, TZ.Z).GetSafeNormal();
						}
					}
					OutIndices.Reserve(IdxView.Num());
					for (int32 i = 0; i + 2 < IdxView.Num(); i += 3)
					{
						const uint32 i0 = IdxView[i], i1 = IdxView[i + 1], i2 = IdxView[i + 2];
						if (i0 < NumV && i1 < NumV && i2 < NumV)
						{
							OutIndices.Add(i0);
							OutIndices.Add(i1);
							OutIndices.Add(i2);
						}
					}
					if (OutIndices.Num() >= 3) return true;
				}
			}

#if WITH_EDITOR
			const int32 SafeLod = FMath::Clamp(RequestedLod, 0, FMath::Max(0, StaticMesh->GetNumSourceModels() - 1));
			if (StaticMesh->IsMeshDescriptionValid(SafeLod))
			{
				if (const FMeshDescription* MD = StaticMesh->GetMeshDescription(SafeLod); MD && !MD->IsEmpty())
				{
					const FVector3f BuildScale3f(StaticMesh->GetSourceModel(SafeLod).BuildSettings.BuildScale3D);
					const FVector3f InvSafeBuildScale(
						FMath::Abs(BuildScale3f.X) > 1.0e-5f ? (1.0f / BuildScale3f.X) : 1.0f,
						FMath::Abs(BuildScale3f.Y) > 1.0e-5f ? (1.0f / BuildScale3f.Y) : 1.0f,
						FMath::Abs(BuildScale3f.Z) > 1.0e-5f ? (1.0f / BuildScale3f.Z) : 1.0f);
					const bool bBuildMirrored = ((BuildScale3f.X * BuildScale3f.Y * BuildScale3f.Z) < 0.0f);
					FStaticMeshConstAttributes Attrs(*MD);
					const TVertexAttributesConstRef<FVector3f> VPos = MD->GetVertexPositions();
					const TVertexInstanceAttributesConstRef<FVector3f> INorm = Attrs.GetVertexInstanceNormals();
					const int32 MaxVID = MD->Vertices().GetArraySize();
					OutPositions.Init(FVector3f::ZeroVector, MaxVID);
					OutNormals.Init(FVector3f::ZeroVector, MaxVID);
					for (const FVertexID VID : MD->Vertices().GetElementIDs())
					{
						const int32 VIdx = VID.GetValue();
						OutPositions[VIdx] = VPos[VID] * BuildScale3f;
						if (INorm.IsValid())
						{
							FVector3f NSum = FVector3f::ZeroVector;
							for (const FVertexInstanceID VIID : MD->GetVertexVertexInstanceIDs(VID))
							{
								if (!INorm[VIID].ContainsNaN()) NSum += (INorm[VIID] * InvSafeBuildScale);
							}
							OutNormals[VIdx] = NSum.GetSafeNormal();
						}
					}
					for (const FTriangleID TID : MD->Triangles().GetElementIDs())
					{
						const TArrayView<const FVertexInstanceID> TI = MD->GetTriangleVertexInstances(TID);
						if (TI.Num() < 3) continue;
						const uint32 v0 = static_cast<uint32>(MD->GetVertexInstanceVertex(TI[0]).GetValue());
						const uint32 v1 = static_cast<uint32>(MD->GetVertexInstanceVertex(TI[1]).GetValue());
						const uint32 v2 = static_cast<uint32>(MD->GetVertexInstanceVertex(TI[2]).GetValue());
						if (v0 < static_cast<uint32>(MaxVID) && v1 < static_cast<uint32>(MaxVID) && v2 < static_cast<uint32>(MaxVID))
						{
							OutIndices.Add(v0);
							OutIndices.Add(bBuildMirrored ? v2 : v1);
							OutIndices.Add(bBuildMirrored ? v1 : v2);
						}
					}
					return OutIndices.Num() >= 3;
				}
			}
#endif
			return false;
		}

		static FVector3f TransformNormalInverseTranspose(const FTransform& Xf, const FVector& N)
		{
			const FVector Scale = Xf.GetScale3D();
			const FVector InvSafeScale(
				FMath::Abs(Scale.X) > 1.0e-5 ? (1.0 / Scale.X) : 1.0,
				FMath::Abs(Scale.Y) > 1.0e-5 ? (1.0 / Scale.Y) : 1.0,
				FMath::Abs(Scale.Z) > 1.0e-5 ? (1.0 / Scale.Z) : 1.0);
			return FVector3f(Xf.GetRotation().RotateVector(N * InvSafeScale).GetSafeNormal());
		}

		static void SwapTriangleWindingIfNegativeScale(const FTransform& Xf, TArray<uint32>& InOutIndices)
		{
			const FVector S = Xf.GetScale3D();
			if ((S.X * S.Y * S.Z) < 0.0)
			{
				for (int32 i = 0; i + 2 < InOutIndices.Num(); i += 3)
				{
					Swap(InOutIndices[i + 1], InOutIndices[i + 2]);
				}
			}
		}

		static float ReflectGarmentClothCollisionThicknessCm(const USkinnedAsset* SkinnedAsset)
		{
			const USkeletalMesh* SkelMesh = Cast<const USkeletalMesh>(SkinnedAsset);
			if (!SkelMesh) return 0.0f;
			for (UClothingAssetBase* Base : SkelMesh->GetMeshClothingAssets())
			{
				const UClothingAssetCommon* Cloth = Cast<const UClothingAssetCommon>(Base);
				if (!Cloth) continue;
				for (const auto& ConfigKV : Cloth->ClothConfigs)
				{
					const UObject* CfgObj = ConfigKV.Value;
					if (!CfgObj || !CfgObj->GetClass()) continue;
					if (const FFloatProperty* ThickProp = FindFProperty<FFloatProperty>(CfgObj->GetClass(), TEXT("CollisionThickness")))
					{
						const float Val = ThickProp->GetPropertyValue_InContainer(CfgObj);
						if (FMath::IsFinite(Val) && Val > 0.0f)
						{
							return Val;
						}
					}
				}
			}
			return 0.0f;
		}

		static bool TryExtractGarmentRestSurfaceInBodyCS(
			UObject* GarmentObj,
			const USkeletalMeshComponent* BodyComp,
			int32 RequestedLod,
			TArray<FVector3f>& OutPositions,
			TArray<FVector3f>& OutNormals,
			TArray<uint32>& OutIndices,
			float& OutReflectedThicknessCm,
			FString& OutGarmentName)
		{
			OutPositions.Reset();
			OutNormals.Reset();
			OutIndices.Reset();
			OutReflectedThicknessCm = 0.0f;
			OutGarmentName.Reset();
			if (!IsValid(GarmentObj) || GarmentObj->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject))
			{
				return false;
			}
			OutGarmentName = GarmentObj->GetName();

			FTransform GarmentToBody = FTransform::Identity;
			bool bApplyGarmentToBody = false;
			if (const UPrimitiveComponent* GarmentPrim = Cast<UPrimitiveComponent>(GarmentObj))
			{
				const USkinnedMeshComponent* GarmentSkinned = Cast<USkinnedMeshComponent>(GarmentPrim);
				const bool bFollowsLeader = (GarmentSkinned && GarmentSkinned->LeaderPoseComponent.IsValid());
				if (BodyComp && !bFollowsLeader && !BodyComp->GetComponentTransform().GetScale3D().IsNearlyZero())
				{
					GarmentToBody = GarmentPrim->GetComponentTransform() * BodyComp->GetComponentTransform().Inverse();
					bApplyGarmentToBody = !GarmentToBody.Equals(FTransform::Identity, 1.0e-3f);
				}
			}

			if (USkinnedMeshComponent* GarmentSkinnedComp = Cast<USkinnedMeshComponent>(GarmentObj))
			{
				if (USkinnedAsset* SkinnedAsset = GarmentSkinnedComp->GetSkinnedAsset())
				{
					OutReflectedThicknessCm = ReflectGarmentClothCollisionThicknessCm(SkinnedAsset);
					FExtractedSurfaceMesh Surf = ExtractSurfaceMesh(SkinnedAsset, RequestedLod, /*bRequireSkinWeights=*/false);
					if (Surf.bValid && Surf.Indices.Num() >= 3)
					{
						if (const USkeletalMeshComponent* GarmentSkelComp = Cast<USkeletalMeshComponent>(GarmentSkinnedComp))
						{
							if (const USkeletalMesh* GarmentSkelMesh = Cast<USkeletalMesh>(SkinnedAsset))
							{
								ApplyActiveComponentMorphTargetsToMesh(GarmentSkelComp, GarmentSkelMesh, Surf);
							}
						}
						OutPositions = MoveTemp(Surf.RestPositions);
						OutNormals = MoveTemp(Surf.RestVertexNormals);
						OutIndices = MoveTemp(Surf.Indices);
					}
				}
				if (OutIndices.Num() < 3)
				{
					FActualGpuMeshReadbackData Readback;
					if (ExtractActualWorldGeometryForPrimitive(GarmentSkinnedComp, Readback) && Readback.Indices.Num() >= 3)
					{
						const FTransform WorldToBody = (BodyComp && !BodyComp->GetComponentTransform().GetScale3D().IsNearlyZero())
							? BodyComp->GetComponentTransform().Inverse()
							: GarmentSkinnedComp->GetComponentTransform().Inverse();
						OutPositions.SetNumUninitialized(Readback.WorldPositions.Num());
						OutNormals.Init(FVector3f::ZeroVector, Readback.WorldPositions.Num());
						for (int32 v = 0; v < Readback.WorldPositions.Num(); ++v)
						{
							OutPositions[v] = FVector3f(WorldToBody.TransformPosition(Readback.WorldPositions[v]));
							if (Readback.WorldNormals.IsValidIndex(v))
							{
								OutNormals[v] = TransformNormalInverseTranspose(WorldToBody, Readback.WorldNormals[v]);
							}
						}
						OutIndices = MoveTemp(Readback.Indices);
						SwapTriangleWindingIfNegativeScale(WorldToBody, OutIndices);
						bApplyGarmentToBody = false;
					}
				}
			}
			else if (USkinnedAsset* SkinnedAsset = Cast<USkinnedAsset>(GarmentObj))
			{
				OutReflectedThicknessCm = ReflectGarmentClothCollisionThicknessCm(SkinnedAsset);
				FExtractedSurfaceMesh Surf = ExtractSurfaceMesh(SkinnedAsset, RequestedLod, /*bRequireSkinWeights=*/false);
				if (Surf.bValid && Surf.Indices.Num() >= 3)
				{
					OutPositions = MoveTemp(Surf.RestPositions);
					OutNormals = MoveTemp(Surf.RestVertexNormals);
					OutIndices = MoveTemp(Surf.Indices);
				}
			}
			else if (const UStaticMeshComponent* StaticComp = Cast<UStaticMeshComponent>(GarmentObj))
			{
				TryExtractStaticMeshSurface(StaticComp->GetStaticMesh(), RequestedLod, OutPositions, OutNormals, OutIndices);
			}
			else if (const UStaticMesh* StaticMesh = Cast<UStaticMesh>(GarmentObj))
			{
				TryExtractStaticMeshSurface(StaticMesh, RequestedLod, OutPositions, OutNormals, OutIndices);
			}
			else if (UPrimitiveComponent* PrimComp = Cast<UPrimitiveComponent>(GarmentObj))
			{
				FActualGpuMeshReadbackData Readback;
				if (ExtractActualWorldGeometryForPrimitive(PrimComp, Readback) && Readback.Indices.Num() >= 3)
				{
					const FTransform WorldToBody = (BodyComp && !BodyComp->GetComponentTransform().GetScale3D().IsNearlyZero())
						? BodyComp->GetComponentTransform().Inverse()
						: PrimComp->GetComponentTransform().Inverse();
					OutPositions.SetNumUninitialized(Readback.WorldPositions.Num());
					OutNormals.Init(FVector3f::ZeroVector, Readback.WorldPositions.Num());
					for (int32 v = 0; v < Readback.WorldPositions.Num(); ++v)
					{
						OutPositions[v] = FVector3f(WorldToBody.TransformPosition(Readback.WorldPositions[v]));
						if (Readback.WorldNormals.IsValidIndex(v))
						{
							OutNormals[v] = TransformNormalInverseTranspose(WorldToBody, Readback.WorldNormals[v]);
						}
					}
					OutIndices = MoveTemp(Readback.Indices);
					SwapTriangleWindingIfNegativeScale(WorldToBody, OutIndices);
					bApplyGarmentToBody = false;
				}
			}

			if (OutIndices.Num() < 3 || OutPositions.Num() == 0)
			{
				return false;
			}
			if (bApplyGarmentToBody)
			{
				for (int32 v = 0; v < OutPositions.Num(); ++v)
				{
					OutPositions[v] = FVector3f(GarmentToBody.TransformPosition(FVector(OutPositions[v])));
					if (OutNormals.IsValidIndex(v) && !OutNormals[v].IsNearlyZero())
					{
						OutNormals[v] = TransformNormalInverseTranspose(GarmentToBody, FVector(OutNormals[v]));
					}
				}
				SwapTriangleWindingIfNegativeScale(GarmentToBody, OutIndices);
			}
			return true;
		}

		static bool SegmentHitsAnyTriangleInGrid(
			const FSurfaceTriGrid& Grid,
			const FVector& StartPt,
			const FVector& EndPt)
		{
			if (Grid.Tris.Num() == 0) return false;
			const FVector SegDelta = EndPt - StartPt;
			const double SegLenSq = SegDelta.SizeSquared();
			if (SegLenSq <= 1.0e-6) return false;

			auto TestSegmentTri = [&](const FMeshTri& T) -> bool
			{
				const FVector E1 = T.P1 - T.P0;
				const FVector E2 = T.P2 - T.P0;
				const FVector H = FVector::CrossProduct(SegDelta, E2);
				const double A = FVector::DotProduct(E1, H);
				if (FMath::Abs(A) <= 1.0e-9) return false;
				const double F = 1.0 / A;
				const FVector S = StartPt - T.P0;
				const double U = F * FVector::DotProduct(S, H);
				if (U < -1.0e-4 || U > 1.0001) return false;
				const FVector Q = FVector::CrossProduct(S, E1);
				const double V = F * FVector::DotProduct(SegDelta, Q);
				if (V < -1.0e-4 || U + V > 1.0001) return false;
				const double HitT = F * FVector::DotProduct(E2, Q);
				return (HitT > 0.03 && HitT < 0.97);
			};

			const FVector MinP = StartPt.ComponentMin(EndPt);
			const FVector MaxP = StartPt.ComponentMax(EndPt);
			const FIntVector CMin = QuantizeCell(MinP, Grid.CellSizeCm);
			const FIntVector CMax = QuantizeCell(MaxP, Grid.CellSizeCm);
			const int64 SpanCells =
				(static_cast<int64>(CMax.X) - static_cast<int64>(CMin.X) + 1) *
				(static_cast<int64>(CMax.Y) - static_cast<int64>(CMin.Y) + 1) *
				(static_cast<int64>(CMax.Z) - static_cast<int64>(CMin.Z) + 1);
			if (SpanCells > 0 && SpanCells <= 512)
			{
				TSet<int32> Tested;
				for (int32 gx = CMin.X; gx <= CMax.X; ++gx)
				{
					for (int32 gy = CMin.Y; gy <= CMax.Y; ++gy)
					{
						for (int32 gz = CMin.Z; gz <= CMax.Z; ++gz)
						{
							if (const TArray<int32>* Bucket = Grid.Grid.Find(FIntVector(gx, gy, gz)))
							{
								for (const int32 TIdx : *Bucket)
								{
									bool bAlready = false;
									Tested.Add(TIdx, &bAlready);
									if (!bAlready && TestSegmentTri(Grid.Tris[TIdx]))
									{
										return true;
									}
								}
							}
						}
					}
				}
				for (const int32 TIdx : Grid.OversizedTris)
				{
					if (!Tested.Contains(TIdx) && TestSegmentTri(Grid.Tris[TIdx]))
					{
						return true;
					}
				}
				return false;
			}

			for (const FMeshTri& T : Grid.Tris)
			{
				if (TestSegmentTri(T)) return true;
			}
			return false;
		}

		static FVector ComputeOutwardPushDirectionFromPrimitive(const FColliderPrimitiveInstance& Prim, const FVector& P)
		{
			if (Prim.Kind == EColliderShapeKind::Sphere)
			{
				return (P - Prim.CenterCS).GetSafeNormal();
			}
			if (Prim.Kind == EColliderShapeKind::Sphyl || Prim.Kind == EColliderShapeKind::TaperedCapsule)
			{
				const FVector BA = Prim.P0CS - Prim.P1CS;
				const double H = BA.Size();
				if (H <= 1.0e-5)
				{
					return (P - Prim.CenterCS).GetSafeNormal();
				}
				const FVector Axis = BA / H;
				const double S = FMath::Clamp(FVector::DotProduct(P - Prim.P1CS, Axis), 0.0, H);
				return (P - (Prim.P1CS + Axis * S)).GetSafeNormal();
			}
			if (Prim.Kind == EColliderShapeKind::Box)
			{
				const FVector Local = Prim.ElemCS.InverseTransformPositionNoScale(P);
				const FVector Clamped(
					FMath::Clamp(Local.X, -Prim.BoxHalfExtents.X, Prim.BoxHalfExtents.X),
					FMath::Clamp(Local.Y, -Prim.BoxHalfExtents.Y, Prim.BoxHalfExtents.Y),
					FMath::Clamp(Local.Z, -Prim.BoxHalfExtents.Z, Prim.BoxHalfExtents.Z));
				const FVector Diff = Local - Clamped;
				if (!Diff.IsNearlyZero())
				{
					return Prim.ElemCS.TransformVectorNoScale(Diff).GetSafeNormal();
				}
				return (P - Prim.CenterCS).GetSafeNormal();
			}
			return (P - Prim.CenterCS).GetSafeNormal();
		}

		static void BuildSurfaceTriGrid(
			const TArray<FVector3f>& Positions,
			const TArray<FVector3f>& VertexNormals,
			const TArray<uint32>& Indices,
			FSurfaceTriGrid& OutGrid)
		{
			OutGrid.Tris.Reset();
			OutGrid.Grid.Reset();
			OutGrid.OversizedTris.Reset();
			OutGrid.OpenEdges.Reset();
			OutGrid.OpenEdgeGrid.Reset();
			OutGrid.Bounds = FBox(ForceInit);

			const int32 NumVerts = Positions.Num();
			for (int32 v = 0; v < NumVerts; ++v)
			{
				if (!Positions[v].ContainsNaN() && Positions[v].GetAbsMax() < 1.0e5f)
				{
					OutGrid.Bounds += FVector(Positions[v]);
				}
			}
			const double MaxExtent = OutGrid.Bounds.IsValid ? OutGrid.Bounds.GetSize().GetMax() : 100.0;
			OutGrid.CellSizeCm = static_cast<float>(FMath::Clamp(MaxExtent * 0.03, 1.5, 6.0));

			// Compute smooth vertex normals from faces if authored normals are missing/zero, and detect raw open borders.
			TArray<FVector> SmoothNormals;
			SmoothNormals.Init(FVector::ZeroVector, NumVerts);
			const bool bHasInputNormals = (VertexNormals.Num() == NumVerts);
			int32 PopulatedNorms = 0;
			if (bHasInputNormals)
			{
				for (int32 v = 0; v < NumVerts; ++v)
				{
					if (!VertexNormals[v].ContainsNaN() && VertexNormals[v].SizeSquared() > 1.0e-4f)
					{
						SmoothNormals[v] = FVector(VertexNormals[v]).GetSafeNormal();
						++PopulatedNorms;
					}
				}
			}

			// 27-neighbor spatial welding strictly for open-border detection (prevents UV seams from reading as open caps)
			TArray<int32> CanonVert;
			CanonVert.Init(INDEX_NONE, NumVerts);
			{
				constexpr float WeldTol = 0.045f;
				constexpr float WeldTolSq = WeldTol * WeldTol;
				TMap<FIntVector, TArray<int32>> WeldGrid;
				TArray<FVector3f> CanonP;
				for (int32 v = 0; v < NumVerts; ++v)
				{
					const FVector3f& P = Positions[v];
					if (P.ContainsNaN() || P.GetAbsMax() >= 1.0e5f) continue;
					const FIntVector C = QuantizeCell(FVector(P), WeldTol);
					int32 Found = INDEX_NONE;
					for (int32 dx = -1; dx <= 1 && Found == INDEX_NONE; ++dx)
					{
						for (int32 dy = -1; dy <= 1 && Found == INDEX_NONE; ++dy)
						{
							for (int32 dz = -1; dz <= 1 && Found == INDEX_NONE; ++dz)
							{
								if (const TArray<int32>* Bucket = WeldGrid.Find(C + FIntVector(dx, dy, dz)))
								{
									for (int32 Cand : *Bucket)
									{
										if (FVector3f::DistSquared(P, CanonP[Cand]) <= WeldTolSq)
										{
											Found = Cand;
											break;
										}
									}
								}
							}
						}
					}
					if (Found == INDEX_NONE)
					{
						Found = CanonP.Add(P);
						WeldGrid.FindOrAdd(C).Add(Found);
					}
					CanonVert[v] = Found;
				}
			}

			auto MakeEKey = [](int32 A, int32 B) -> uint64
			{
				const uint32 Lo = static_cast<uint32>(FMath::Min(A, B));
				const uint32 Hi = static_cast<uint32>(FMath::Max(A, B));
				return (static_cast<uint64>(Hi) << 32) | static_cast<uint64>(Lo);
			};

			struct FEdgeTrack
			{
				int32 Count = 0;
				FVector A = FVector::ZeroVector;
				FVector B = FVector::ZeroVector;
				FVector Opp = FVector::ZeroVector;
			};
			TMap<uint64, FEdgeTrack> EdgeTracks;

			const int32 NumIdx = Indices.Num();
			if (PopulatedNorms < NumVerts / 4)
			{
				for (int32 i = 0; i + 2 < NumIdx; i += 3)
				{
					const uint32 i0 = Indices[i], i1 = Indices[i + 1], i2 = Indices[i + 2];
					if (i0 >= static_cast<uint32>(NumVerts) || i1 >= static_cast<uint32>(NumVerts) || i2 >= static_cast<uint32>(NumVerts)) continue;
					const FVector3f& P0 = Positions[i0], &P1 = Positions[i1], &P2 = Positions[i2];
					if (P0.ContainsNaN() || P1.ContainsNaN() || P2.ContainsNaN()) continue;
					const FVector AreaN = FVector::CrossProduct(FVector(P2 - P0), FVector(P1 - P0));
					if (!AreaN.ContainsNaN())
					{
						SmoothNormals[i0] += AreaN;
						SmoothNormals[i1] += AreaN;
						SmoothNormals[i2] += AreaN;
					}
				}
				for (int32 v = 0; v < NumVerts; ++v)
				{
					SmoothNormals[v] = SmoothNormals[v].GetSafeNormal();
				}
			}

			OutGrid.Tris.Reserve(NumIdx / 3);
			for (int32 i = 0; i + 2 < NumIdx; i += 3)
			{
				const uint32 i0 = Indices[i], i1 = Indices[i + 1], i2 = Indices[i + 2];
				if (i0 >= static_cast<uint32>(NumVerts) || i1 >= static_cast<uint32>(NumVerts) || i2 >= static_cast<uint32>(NumVerts)) continue;
				const FVector3f& P0f = Positions[i0], &P1f = Positions[i1], &P2f = Positions[i2];
				if (P0f.ContainsNaN() || P1f.ContainsNaN() || P2f.ContainsNaN() ||
					P0f.GetAbsMax() >= 1.0e5f || P1f.GetAbsMax() >= 1.0e5f || P2f.GetAbsMax() >= 1.0e5f)
				{
					continue;
				}
				const FVector P0(P0f), P1(P1f), P2(P2f);
				FVector FaceN = FVector::CrossProduct(P2 - P0, P1 - P0);
				if (!FaceN.Normalize()) continue;
				const FVector N0 = SmoothNormals[i0].IsNearlyZero() ? FaceN : SmoothNormals[i0];
				const FVector N1 = SmoothNormals[i1].IsNearlyZero() ? FaceN : SmoothNormals[i1];
				const FVector N2 = SmoothNormals[i2].IsNearlyZero() ? FaceN : SmoothNormals[i2];
				const FVector AvgVN = N0 + N1 + N2;
				if (!AvgVN.IsNearlyZero() && FVector::DotProduct(FaceN, AvgVN) < 0.0)
				{
					FaceN = -FaceN;
				}

				const int32 TIdx = OutGrid.Tris.Add({ P0, P1, P2, N0, N1, N2, FaceN });
				const FVector MinP = P0.ComponentMin(P1).ComponentMin(P2);
				const FVector MaxP = P0.ComponentMax(P1).ComponentMax(P2);
				const FIntVector CMin = QuantizeCell(MinP, OutGrid.CellSizeCm);
				const FIntVector CMax = QuantizeCell(MaxP, OutGrid.CellSizeCm);
				const int64 SpanX = static_cast<int64>(CMax.X) - static_cast<int64>(CMin.X) + 1;
				const int64 SpanY = static_cast<int64>(CMax.Y) - static_cast<int64>(CMin.Y) + 1;
				const int64 SpanZ = static_cast<int64>(CMax.Z) - static_cast<int64>(CMin.Z) + 1;
				if (SpanX <= 0 || SpanY <= 0 || SpanZ <= 0 || SpanX > 16 || SpanY > 16 || SpanZ > 16 || (SpanX * SpanY * SpanZ) > 64)
				{
					OutGrid.OversizedTris.Add(TIdx);
				}
				else
				{
					for (int32 gx = CMin.X; gx <= CMax.X; ++gx)
					{
						for (int32 gy = CMin.Y; gy <= CMax.Y; ++gy)
						{
							for (int32 gz = CMin.Z; gz <= CMax.Z; ++gz)
							{
								OutGrid.Grid.FindOrAdd(FIntVector(gx, gy, gz)).Add(TIdx);
							}
						}
					}
				}

				const int32 C0 = CanonVert[i0], C1 = CanonVert[i1], C2 = CanonVert[i2];
				if (C0 != INDEX_NONE && C1 != INDEX_NONE && C2 != INDEX_NONE)
				{
					const int32 Pairs[3][2] = { { C0, C1 }, { C1, C2 }, { C2, C0 } };
					const FVector Pts[3][3] = { { P0, P1, P2 }, { P1, P2, P0 }, { P2, P0, P1 } };
					for (int32 p = 0; p < 3; ++p)
					{
						if (Pairs[p][0] == Pairs[p][1]) continue;
						FEdgeTrack& ET = EdgeTracks.FindOrAdd(MakeEKey(Pairs[p][0], Pairs[p][1]));
						++ET.Count;
						ET.A = Pts[p][0];
						ET.B = Pts[p][1];
						ET.Opp = Pts[p][2];
					}
				}
			}

			for (const auto& EKV : EdgeTracks)
			{
				if (EKV.Value.Count != 1) continue;
				const FVector Mid = 0.5 * (EKV.Value.A + EKV.Value.B);
				const FVector EDir = (EKV.Value.B - EKV.Value.A).GetSafeNormal();
				FVector HoleDir = (Mid - EKV.Value.Opp) - EDir * FVector::DotProduct(Mid - EKV.Value.Opp, EDir);
				if (HoleDir.Normalize())
				{
					const int32 OEIdx = OutGrid.OpenEdges.Add({ EKV.Value.A, EKV.Value.B, HoleDir });
					// Register open edge across its full segment AABB cells (handles coarse >3 cm neck/wrist open edges!)
					const FIntVector CMin = QuantizeCell(EKV.Value.A.ComponentMin(EKV.Value.B), OutGrid.CellSizeCm);
					const FIntVector CMax = QuantizeCell(EKV.Value.A.ComponentMax(EKV.Value.B), OutGrid.CellSizeCm);
					const int64 SpanX = static_cast<int64>(CMax.X) - static_cast<int64>(CMin.X) + 1;
					const int64 SpanY = static_cast<int64>(CMax.Y) - static_cast<int64>(CMin.Y) + 1;
					const int64 SpanZ = static_cast<int64>(CMax.Z) - static_cast<int64>(CMin.Z) + 1;
					if (SpanX > 0 && SpanY > 0 && SpanZ > 0 && (SpanX * SpanY * SpanZ) <= 64)
					{
						for (int32 gx = CMin.X; gx <= CMax.X; ++gx)
						{
							for (int32 gy = CMin.Y; gy <= CMax.Y; ++gy)
							{
								for (int32 gz = CMin.Z; gz <= CMax.Z; ++gz)
								{
									OutGrid.OpenEdgeGrid.FindOrAdd(FIntVector(gx, gy, gz)).Add(OEIdx);
								}
							}
						}
					}
					else
					{
						OutGrid.OpenEdgeGrid.FindOrAdd(QuantizeCell(EKV.Value.A, OutGrid.CellSizeCm)).AddUnique(OEIdx);
						OutGrid.OpenEdgeGrid.FindOrAdd(QuantizeCell(Mid, OutGrid.CellSizeCm)).AddUnique(OEIdx);
						OutGrid.OpenEdgeGrid.FindOrAdd(QuantizeCell(EKV.Value.B, OutGrid.CellSizeCm)).AddUnique(OEIdx);
					}
				}
			}
		}

		// Returns true if query found a closest triangle; OutSignedDistCm > 0 means outside skin, <= 0 inside skin.
		static bool QuerySignedDistanceToSurface(
			const FSurfaceTriGrid& Grid,
			const FVector& QueryPos,
			TArray<uint32>& VisitStamp,
			uint32& CurStamp,
			float& OutSignedDistCm,
			float& OutUnsignedDistCm,
			bool& OutNearOpenBoundaryCap)
		{
			OutSignedDistCm = 0.0f;
			OutUnsignedDistCm = 0.0f;
			OutNearOpenBoundaryCap = false;
			if (Grid.Tris.Num() == 0 || QueryPos.ContainsNaN()) return false;

			if (VisitStamp.Num() != Grid.Tris.Num())
			{
				VisitStamp.Init(0u, Grid.Tris.Num());
				CurStamp = 0u;
			}
			++CurStamp;
			if (CurStamp == 0u)
			{
				FMemory::Memzero(VisitStamp.GetData(), static_cast<SIZE_T>(VisitStamp.Num()) * sizeof(uint32));
				CurStamp = 1u;
			}

			double BestD2 = DBL_MAX;
			int32 BestTriIdx = INDEX_NONE;
			FVector BestClosest = FVector::ZeroVector;

			auto TestTri = [&](int32 TIdx)
			{
				if (VisitStamp[TIdx] == CurStamp) return;
				VisitStamp[TIdx] = CurStamp;
				const FMeshTri& T = Grid.Tris[TIdx];
				const FVector C = FMath::ClosestPointOnTriangleToPoint(QueryPos, T.P0, T.P1, T.P2);
				const double D2 = FVector::DistSquared(QueryPos, C);
				if (D2 < BestD2)
				{
					BestD2 = D2;
					BestTriIdx = TIdx;
					BestClosest = C;
				}
			};

			const FIntVector QC = QuantizeCell(QueryPos, Grid.CellSizeCm);
			constexpr int32 MaxShellRadius = 6;
			for (int32 r = 0; r <= MaxShellRadius; ++r)
			{
				for (int32 dx = -r; dx <= r; ++dx)
				{
					for (int32 dy = -r; dy <= r; ++dy)
					{
						for (int32 dz = -r; dz <= r; ++dz)
						{
							if (r > 0 && FMath::Abs(dx) != r && FMath::Abs(dy) != r && FMath::Abs(dz) != r) continue;
							if (const TArray<int32>* Bucket = Grid.Grid.Find(QC + FIntVector(dx, dy, dz)))
							{
								for (const int32 TIdx : *Bucket) TestTri(TIdx);
							}
						}
					}
				}
				const double ShellBound = static_cast<double>(r) * static_cast<double>(Grid.CellSizeCm);
				if (BestTriIdx != INDEX_NONE && BestD2 <= ShellBound * ShellBound)
				{
					break;
				}
			}
			for (const int32 TIdx : Grid.OversizedTris)
			{
				TestTri(TIdx);
			}
			// Fallback full scan whenever no triangle was verified within MaxShellRadius * CellSizeCm
			// (handles both large protrusions > 18 cm, diagonal shell corners, and meshes with OversizedTris!).
			const double MaxVerifiedR = static_cast<double>(MaxShellRadius) * static_cast<double>(Grid.CellSizeCm);
			if (BestTriIdx == INDEX_NONE || BestD2 > MaxVerifiedR * MaxVerifiedR)
			{
				for (int32 TIdx = 0; TIdx < Grid.Tris.Num(); ++TIdx)
				{
					TestTri(TIdx);
				}
			}
			if (BestTriIdx == INDEX_NONE || !FMath::IsFinite(BestD2)) return false;

			const FMeshTri& T = Grid.Tris[BestTriIdx];
			const FVector V0 = T.P1 - T.P0;
			const FVector V1 = T.P2 - T.P0;
			const FVector V2 = BestClosest - T.P0;
			const double D00 = FVector::DotProduct(V0, V0);
			const double D01 = FVector::DotProduct(V0, V1);
			const double D11 = FVector::DotProduct(V1, V1);
			const double D20 = FVector::DotProduct(V2, V0);
			const double D21 = FVector::DotProduct(V2, V1);
			const double Denom = D00 * D11 - D01 * D01;
			FVector SurfN = T.FaceNorm;
			if (FMath::Abs(Denom) > 1.0e-12)
			{
				const double InvDenom = 1.0 / Denom;
				const double BaryV = (D11 * D20 - D01 * D21) * InvDenom;
				const double BaryW = (D00 * D21 - D01 * D20) * InvDenom;
				const double BaryU = 1.0 - BaryV - BaryW;
				const bool bStrictInterior = (BaryU > 1.0e-3 && BaryV > 1.0e-3 && BaryW > 1.0e-3);
				if (!bStrictInterior)
				{
					const FVector SmoothN = (T.N0 * FMath::Clamp(BaryU, 0.0, 1.0) +
						T.N1 * FMath::Clamp(BaryV, 0.0, 1.0) +
						T.N2 * FMath::Clamp(BaryW, 0.0, 1.0)).GetSafeNormal();
					if (!SmoothN.IsNearlyZero())
					{
						SurfN = SmoothN;
					}
				}
			}

			const double UnsignedCm = FMath::Sqrt(BestD2);
			const FVector Delta = QueryPos - BestClosest;
			double DotN = FVector::DotProduct(Delta, SurfN);
			// Confirm negative interior signs with 1D signed ray winding so capsule samples sitting outside a thin shell
			// or concave crevice (axilla/groin/cleavage) never false-flip inside due to a single triangle normal dot test.
			if (DotN < 0.0 && UnsignedCm > 0.05 && Grid.Tris.Num() >= 4)
			{
				++CurStamp;
				if (CurStamp == 0u)
				{
					FMemory::Memzero(VisitStamp.GetData(), static_cast<SIZE_T>(VisitStamp.Num()) * sizeof(uint32));
					CurStamp = 1u;
				}
				FVector RayDir = (BestClosest - QueryPos).GetSafeNormal();
				if (RayDir.IsNearlyZero()) RayDir = SurfN;
				const double MaxRayCm = FMath::Max(UnsignedCm * 4.0 + 4.0, 12.0);

				TArray<int32, TInlineAllocator<96>> WindCandTris;
				const FIntVector BestCell = QuantizeCell(BestClosest, Grid.CellSizeCm);
				const int32 Pad = 2;
				const FIntVector MinC(FMath::Min(QC.X, BestCell.X) - Pad, FMath::Min(QC.Y, BestCell.Y) - Pad, FMath::Min(QC.Z, BestCell.Z) - Pad);
				const FIntVector MaxC(FMath::Max(QC.X, BestCell.X) + Pad, FMath::Max(QC.Y, BestCell.Y) + Pad, FMath::Max(QC.Z, BestCell.Z) + Pad);
				const int64 CellVol = static_cast<int64>(MaxC.X - MinC.X + 1) * static_cast<int64>(MaxC.Y - MinC.Y + 1) * static_cast<int64>(MaxC.Z - MinC.Z + 1);

				auto GetGridTri = [&](int32 TriIdx, FVector& OutP0, FVector& OutP1, FVector& OutP2, FVector& OutUnitN) -> bool
				{
					if (!Grid.Tris.IsValidIndex(TriIdx)) return false;
					const FMeshTri& MT = Grid.Tris[TriIdx];
					OutP0 = MT.P0;
					OutP1 = MT.P1;
					OutP2 = MT.P2;
					OutUnitN = MT.FaceNorm;
					return !OutUnitN.IsNearlyZero();
				};
				auto GatherRayAabbTris = [&](TArray<int32, TInlineAllocator<96>>& OutTris)
				{
					OutTris.Reset();
					const FVector RayEndA = QueryPos + RayDir * MaxRayCm;
					const FVector RayEndB = (!SurfN.IsNearlyZero()) ? (QueryPos + SurfN * MaxRayCm) : RayEndA;
					const FVector SegMin = QueryPos.ComponentMin(RayEndA).ComponentMin(RayEndB) - FVector(0.5);
					const FVector SegMax = QueryPos.ComponentMax(RayEndA).ComponentMax(RayEndB) + FVector(0.5);
					for (int32 TIdx = 0; TIdx < Grid.Tris.Num(); ++TIdx)
					{
						const FMeshTri& MT = Grid.Tris[TIdx];
						const FVector TMin = MT.P0.ComponentMin(MT.P1).ComponentMin(MT.P2);
						const FVector TMax = MT.P0.ComponentMax(MT.P1).ComponentMax(MT.P2);
						if (TMax.X >= SegMin.X && TMin.X <= SegMax.X &&
							TMax.Y >= SegMin.Y && TMin.Y <= SegMax.Y &&
							TMax.Z >= SegMin.Z && TMin.Z <= SegMax.Z)
						{
							OutTris.Add(TIdx);
						}
					}
				};
				auto ComputeRayBoxExitDist = [](const FVector& Origin, const FVector& Dir, const FVector& BoxMin, const FVector& BoxMax, double MaxLimit) -> double
				{
					double TExit = MaxLimit;
					auto ClampAxis = [&](double O, double D, double Mn, double Mx)
					{
						if (FMath::Abs(D) > 1.0e-8)
						{
							const double Bound = (D > 0.0) ? Mx : Mn;
							const double T = (Bound - O) / D;
							TExit = FMath::Min(TExit, FMath::Max(0.0, T));
						}
					};
					ClampAxis(Origin.X, Dir.X, BoxMin.X, BoxMax.X);
					ClampAxis(Origin.Y, Dir.Y, BoxMin.Y, BoxMax.Y);
					ClampAxis(Origin.Z, Dir.Z, BoxMin.Z, BoxMax.Z);
					return TExit;
				};
				auto RunDualWindingRays = [&](const TArray<int32, TInlineAllocator<96>>& CandTris, double MaxRayA, double MaxRayB) -> bool
				{
					if (CandTris.Num() == 0) return false;
					if (MaxRayA > 1.0e-4 && ConfirmInteriorPointBySignedRayWinding(QueryPos, RayDir, MaxRayA, CandTris, GetGridTri))
					{
						return true;
					}
					if (MaxRayB > 1.0e-4 && !SurfN.IsNearlyZero() && FVector::DotProduct(RayDir, SurfN) < 0.98)
					{
						return ConfirmInteriorPointBySignedRayWinding(QueryPos, SurfN, MaxRayB, CandTris, GetGridTri);
					}
					return false;
				};

				bool bUsedFastPath = false;
				double FastMaxRayA = MaxRayCm;
				double FastMaxRayB = MaxRayCm;
				if (CellVol <= 729 && UnsignedCm <= 6.0 * Grid.CellSizeCm)
				{
					bUsedFastPath = true;
					// Clamp fast-path rays strictly inside the [MinC, MaxC+1] world AABB where WindCandTris is 100% complete
					// (preventing distant Grid.OversizedTris outside the local box from creating false unpaired exits!).
					const FVector LocalBoxMin(
						static_cast<double>(MinC.X) * Grid.CellSizeCm,
						static_cast<double>(MinC.Y) * Grid.CellSizeCm,
						static_cast<double>(MinC.Z) * Grid.CellSizeCm);
					const FVector LocalBoxMax(
						static_cast<double>(MaxC.X + 1) * Grid.CellSizeCm,
						static_cast<double>(MaxC.Y + 1) * Grid.CellSizeCm,
						static_cast<double>(MaxC.Z + 1) * Grid.CellSizeCm);
					FastMaxRayA = ComputeRayBoxExitDist(QueryPos, RayDir, LocalBoxMin, LocalBoxMax, MaxRayCm);
					FastMaxRayB = (!SurfN.IsNearlyZero())
						? ComputeRayBoxExitDist(QueryPos, SurfN, LocalBoxMin, LocalBoxMax, MaxRayCm)
						: 0.0;
					for (int32 cx = MinC.X; cx <= MaxC.X; ++cx)
					{
						for (int32 cy = MinC.Y; cy <= MaxC.Y; ++cy)
						{
							for (int32 cz = MinC.Z; cz <= MaxC.Z; ++cz)
							{
								if (const TArray<int32>* Bucket = Grid.Grid.Find(FIntVector(cx, cy, cz)))
								{
									for (const int32 TIdx : *Bucket)
									{
										if (VisitStamp[TIdx] != CurStamp)
										{
											VisitStamp[TIdx] = CurStamp;
											WindCandTris.Add(TIdx);
										}
									}
								}
							}
						}
					}
					for (const int32 TIdx : Grid.OversizedTris)
					{
						if (VisitStamp[TIdx] != CurStamp)
						{
							VisitStamp[TIdx] = CurStamp;
							WindCandTris.Add(TIdx);
						}
					}
					if (Grid.Tris.IsValidIndex(BestTriIdx) && VisitStamp[BestTriIdx] != CurStamp)
					{
						VisitStamp[BestTriIdx] = CurStamp;
						WindCandTris.Add(BestTriIdx);
					}
				}
				else
				{
					GatherRayAabbTris(WindCandTris);
				}

				bool bConfirmedInterior = RunDualWindingRays(WindCandTris, bUsedFastPath ? FastMaxRayA : MaxRayCm, bUsedFastPath ? FastMaxRayB : MaxRayCm);
				// If the bounded local-cell fast path failed to confirm interior (e.g. Ray 1 hit a grazing bevel/saddle
				// edge and Ray 2 along SurfN exited past MaxC), re-check against the full ray-segment AABB before flipping sign!
				if (!bConfirmedInterior && bUsedFastPath)
				{
					GatherRayAabbTris(WindCandTris);
					bConfirmedInterior = RunDualWindingRays(WindCandTris, MaxRayCm, MaxRayCm);
				}
				if (WindCandTris.Num() > 0 && !bConfirmedInterior)
				{
					DotN = FMath::Abs(DotN);
				}
			}
			// Use true unsigned magnitude with sign determined by SurfN (accurate even on grazing corner rays!)
			OutUnsignedDistCm = static_cast<float>(UnsignedCm);
			OutSignedDistCm = (UnsignedCm > 1.0e-5)
				? static_cast<float>((DotN >= 0.0) ? UnsignedCm : -UnsignedCm)
				: 0.0f;

			// Check if ClosestPt lies right on a raw open mesh cap (e.g. open neck/wrist on split MetaHuman Body)
			if (OutSignedDistCm > 0.0f && Grid.OpenEdges.Num() > 0)
			{
				const FIntVector OC = QuantizeCell(BestClosest, Grid.CellSizeCm);
				double BestOED2 = 1.5 * 1.5;
				int32 BestOE = INDEX_NONE;
				for (int32 dx = -1; dx <= 1; ++dx)
				{
					for (int32 dy = -1; dy <= 1; ++dy)
					{
						for (int32 dz = -1; dz <= 1; ++dz)
						{
							if (const TArray<int32>* OB = Grid.OpenEdgeGrid.Find(OC + FIntVector(dx, dy, dz)))
							{
								for (const int32 OEIdx : *OB)
								{
									const FOpenBorderEdge& OE = Grid.OpenEdges[OEIdx];
									const FVector ClosestSegPt = FMath::ClosestPointOnSegment(BestClosest, OE.A, OE.B);
									const double D2 = FVector::DistSquared(BestClosest, ClosestSegPt);
									if (D2 < BestOED2) { BestOED2 = D2; BestOE = OEIdx; }
								}
							}
						}
					}
				}
				if (BestOE != INDEX_NONE && UnsignedCm > 1.0e-4)
				{
					const FVector Dir = Delta / UnsignedCm;
					if (FVector::DotProduct(Dir, Grid.OpenEdges[BestOE].OutHoleDir) > 0.30)
					{
						OutNearOpenBoundaryCap = true;
					}
				}
			}
			return true;
		}

		// Generates deterministic quasi-uniform surface samples on any collider primitive.
		static void PopulatePrimitiveSurfaceSamples(FColliderPrimitiveInstance& Prim)
		{
			Prim.SurfaceSamplesCS.Reset();
			constexpr double GoldenAngle = 2.39996322972865332; // pi * (3 - sqrt(5))

			if (Prim.Kind == EColliderShapeKind::Sphere)
			{
				constexpr int32 N = 48;
				Prim.SurfaceSamplesCS.Reserve(N);
				for (int32 i = 0; i < N; ++i)
				{
					const double Y = 1.0 - (2.0 * (static_cast<double>(i) + 0.5)) / static_cast<double>(N);
					const double Rxy = FMath::Sqrt(FMath::Max(0.0, 1.0 - Y * Y));
					const double Theta = GoldenAngle * static_cast<double>(i);
					const FVector Dir(FMath::Cos(Theta) * Rxy, FMath::Sin(Theta) * Rxy, Y);
					Prim.SurfaceSamplesCS.Add(Prim.CenterCS + Dir * static_cast<double>(Prim.Radius0));
				}
			}
			else if (Prim.Kind == EColliderShapeKind::Sphyl || Prim.Kind == EColliderShapeKind::TaperedCapsule)
			{
				const FVector XAx = Prim.ElemCS.GetUnitAxis(EAxis::X);
				const FVector YAx = Prim.ElemCS.GetUnitAxis(EAxis::Y);
				const double R0 = static_cast<double>(Prim.Radius0);
				const double R1 = static_cast<double>(Prim.Radius1);
				const double H = FVector::Dist(Prim.P0CS, Prim.P1CS);
				// Exact UE 5.9 Chaos::FTaperedCapsule::PhiWithNormal zero-level surface (TaperedCapsule.h:111-119 &
				// ChaosClothingSimulationCollider.cpp:680-687): orthogonal axis projection clamped to [0, H] with
				// linearly interpolated radius Lerp(R1, R0, s / H) + upper R0 hemisphere at P0CS + lower R1 hemisphere at P1CS.
				if (H <= 1.0e-4)
				{
					const double DomR = FMath::Max(R0, R1);
					constexpr int32 N = 48;
					Prim.SurfaceSamplesCS.Reserve(N);
					for (int32 i = 0; i < N; ++i)
					{
						const double Y = 1.0 - (2.0 * (static_cast<double>(i) + 0.5)) / static_cast<double>(N);
						const double Rxy = FMath::Sqrt(FMath::Max(0.0, 1.0 - Y * Y));
						const double Theta = GoldenAngle * static_cast<double>(i);
						const FVector Dir(FMath::Cos(Theta) * Rxy, FMath::Sin(Theta) * Rxy, Y);
						Prim.SurfaceSamplesCS.Add(Prim.CenterCS + Dir * DomR);
					}
				}
				else
				{
					const FVector Axis = (Prim.P0CS - Prim.P1CS) / H;
					constexpr int32 Segs = 12;
					const int32 AxialRings = FMath::Clamp(FMath::RoundToInt(Prim.CylinderLength / 2.5f) + 2, 5, 13);
					Prim.SurfaceSamplesCS.Reserve(AxialRings * Segs + 2 * (Segs + 1));

					for (int32 r = 0; r < AxialRings; ++r)
					{
						const double T = (AxialRings > 1) ? (static_cast<double>(r) / static_cast<double>(AxialRings - 1)) : 0.5;
						const FVector RingCenter = FMath::Lerp(Prim.P1CS, Prim.P0CS, T);
						const double Rad = FMath::Lerp(R1, R0, T);
						for (int32 s = 0; s < Segs; ++s)
						{
							const double Ang = (2.0 * UE_DOUBLE_PI * static_cast<double>(s)) / static_cast<double>(Segs);
							const FVector Radial = XAx * FMath::Cos(Ang) + YAx * FMath::Sin(Ang);
							Prim.SurfaceSamplesCS.Add(RingCenter + Radial * Rad);
						}
					}
					// Top hemisphere [0 .. +PI/2] around P0CS (Radius0) and Bottom hemisphere [-PI/2 .. 0] around P1CS (Radius1)
					Prim.SurfaceSamplesCS.Add(Prim.P0CS + Axis * R0);
					Prim.SurfaceSamplesCS.Add(Prim.P1CS - Axis * R1);
					const double TopMidElev = 0.25 * UE_DOUBLE_PI;
					const double BotMidElev = -0.25 * UE_DOUBLE_PI;
					const double TopCos = FMath::Cos(TopMidElev), TopSin = FMath::Sin(TopMidElev);
					const double BotCos = FMath::Cos(BotMidElev), BotSin = FMath::Sin(BotMidElev);
					for (int32 s = 0; s < Segs; ++s)
					{
						const double Ang = (2.0 * UE_DOUBLE_PI * static_cast<double>(s)) / static_cast<double>(Segs);
						const FVector Radial = XAx * FMath::Cos(Ang) + YAx * FMath::Sin(Ang);
						Prim.SurfaceSamplesCS.Add(Prim.P0CS + (Radial * TopCos + Axis * TopSin) * R0);
						Prim.SurfaceSamplesCS.Add(Prim.P1CS + (Radial * BotCos + Axis * BotSin) * R1);
					}
				}
			}
			else if (Prim.Kind == EColliderShapeKind::Box)
			{
				const FVector H = Prim.BoxHalfExtents;
				const double Coords[3] = { -1.0, 0.0, 1.0 };
				Prim.SurfaceSamplesCS.Reserve(26);
				for (int32 ix = 0; ix < 3; ++ix)
				{
					for (int32 iy = 0; iy < 3; ++iy)
					{
						for (int32 iz = 0; iz < 3; ++iz)
						{
							if (ix == 1 && iy == 1 && iz == 1) continue;
							const FVector LocalPt(Coords[ix] * H.X, Coords[iy] * H.Y, Coords[iz] * H.Z);
							Prim.SurfaceSamplesCS.Add(Prim.ElemCS.TransformPositionNoScale(LocalPt));
						}
					}
				}
			}
			else if (Prim.Kind == EColliderShapeKind::Convex)
			{
				const int32 NumV = Prim.ConvexVertsCS.Num();
				if (NumV > 0)
				{
					const int32 Step = FMath::Max(1, NumV / 64);
					for (int32 i = 0; i < NumV; i += Step)
					{
						Prim.SurfaceSamplesCS.Add(Prim.ConvexVertsCS[i]);
					}
					for (int32 t = 0; t + 2 < Prim.ConvexIndices.Num(); t += 3)
					{
						const int32 a = Prim.ConvexIndices[t], b = Prim.ConvexIndices[t + 1], c = Prim.ConvexIndices[t + 2];
						if (Prim.ConvexVertsCS.IsValidIndex(a) && Prim.ConvexVertsCS.IsValidIndex(b) && Prim.ConvexVertsCS.IsValidIndex(c))
						{
							Prim.SurfaceSamplesCS.Add((Prim.ConvexVertsCS[a] + Prim.ConvexVertsCS[b] + Prim.ConvexVertsCS[c]) / 3.0);
							if (Prim.SurfaceSamplesCS.Num() >= 96) break;
						}
					}
				}
			}
		}

		// Returns exact outside distance (cm, 0 if inside or on surface) from P to Prim.
		static float DistanceOutsidePrimitiveCm(const FColliderPrimitiveInstance& Prim, const FVector& P)
		{
			if (Prim.Kind == EColliderShapeKind::Sphere)
			{
				return static_cast<float>(FMath::Max(FVector::Dist(P, Prim.CenterCS) - static_cast<double>(Prim.Radius0), 0.0));
			}
			if (Prim.Kind == EColliderShapeKind::Sphyl || Prim.Kind == EColliderShapeKind::TaperedCapsule)
			{
				// Exact UE 5.9 Chaos::FTaperedCapsule::PhiWithNormal (TaperedCapsule.h:111-119):
				// orthogonal axis projection clamped to [0, H] with linearly interpolated radius Lerp(R1, R0, s / H).
				// Crucially, when 0 < H < |R0 - R1|, UE 5.9 guillotines the larger sphere past the smaller endcap!
				const FVector BA = Prim.P0CS - Prim.P1CS;
				const double H = BA.Size();
				const double R0 = static_cast<double>(Prim.Radius0);
				const double R1 = static_cast<double>(Prim.Radius1);
				if (H <= 1.0e-6)
				{
					const double DomR = FMath::Max(R0, R1);
					return static_cast<float>(FMath::Max(FVector::Dist(P, Prim.CenterCS) - DomR, 0.0));
				}
				const FVector Axis = BA / H;
				const double DistanceAlongAxis = FMath::Clamp(FVector::DotProduct(P - Prim.P1CS, Axis), 0.0, H);
				const FVector ClosestPoint = Prim.P1CS + Axis * DistanceAlongAxis;
				const double Radius = FMath::Lerp(R1, R0, DistanceAlongAxis / H);
				const double Phi = FVector::Dist(P, ClosestPoint) - Radius;
				return static_cast<float>(FMath::Max(Phi, 0.0));
			}
			if (Prim.Kind == EColliderShapeKind::Box)
			{
				const FVector Local = Prim.ElemCS.InverseTransformPositionNoScale(P).GetAbs();
				const FVector Excess(
					FMath::Max(Local.X - Prim.BoxHalfExtents.X, 0.0),
					FMath::Max(Local.Y - Prim.BoxHalfExtents.Y, 0.0),
					FMath::Max(Local.Z - Prim.BoxHalfExtents.Z, 0.0));
				return static_cast<float>(Excess.Size());
			}
			if (Prim.Kind == EColliderShapeKind::Convex)
			{
				const bool bInsideBounds = Prim.BoundsCS.IsInsideOrOn(P);
				if (Prim.ConvexIndices.Num() < 12)
				{
					return bInsideBounds ? 0.0f : static_cast<float>(FMath::Sqrt(Prim.BoundsCS.ComputeSquaredDistanceToPoint(P)));
				}
				double BestD2 = DBL_MAX;
				bool bAllInside = bInsideBounds;
				int32 ValidFaceCount = 0;
				for (int32 t = 0; t + 2 < Prim.ConvexIndices.Num(); t += 3)
				{
					const int32 a = Prim.ConvexIndices[t], b = Prim.ConvexIndices[t + 1], c = Prim.ConvexIndices[t + 2];
					if (!Prim.ConvexVertsCS.IsValidIndex(a) || !Prim.ConvexVertsCS.IsValidIndex(b) || !Prim.ConvexVertsCS.IsValidIndex(c)) continue;
					const FVector& A = Prim.ConvexVertsCS[a];
					const FVector& B = Prim.ConvexVertsCS[b];
					const FVector& C = Prim.ConvexVertsCS[c];
					const FVector Closest = FMath::ClosestPointOnTriangleToPoint(P, A, B, C);
					BestD2 = FMath::Min(BestD2, FVector::DistSquared(P, Closest));
					FVector FN = FVector::CrossProduct(C - A, B - A);
					if (FN.Normalize())
					{
						++ValidFaceCount;
						// Orient outward away from convex centroid
						if (FVector::DotProduct(FN, A - Prim.CenterCS) < 0.0) FN = -FN;
						if (FVector::DotProduct(P - A, FN) > 1.0e-3) bAllInside = false;
					}
				}
				if (bAllInside && ValidFaceCount >= 4) return 0.0f;
				if (BestD2 < DBL_MAX) return static_cast<float>(FMath::Sqrt(BestD2));
				return static_cast<float>(FMath::Sqrt(Prim.BoundsCS.ComputeSquaredDistanceToPoint(P)));
			}
			return FLT_MAX;
		}

		static void ExtractPrimitivesForPhysicsAsset(
			const UPhysicsAsset* PA,
			bool bIsCompanion,
			const FReferenceSkeleton& RefSkel,
			const TArray<FTransform>& BoneCS,
			TArray<FColliderPrimitiveInstance>& OutPrims,
			int32& OutBodySetupCount)
		{
			if (!PA) return;
			const FString PAName = PA->GetName();
			for (const TObjectPtr<USkeletalBodySetup>& BS : PA->SkeletalBodySetups)
			{
				if (!BS) continue;
				const int32 BoneIdx = RefSkel.FindBoneIndex(BS->BoneName);
				if (BoneIdx == INDEX_NONE || !BoneCS.IsValidIndex(BoneIdx)) continue;
				const FTransform& BoneTM = BoneCS[BoneIdx];
				if (BoneTM.ContainsNaN()) continue;
				const FVector BoneScale = BoneTM.GetScale3D();
				++OutBodySetupCount;

				const FKAggregateGeom& Agg = BS->AggGeom;

				for (int32 i = 0; i < Agg.SphereElems.Num(); ++i)
				{
					const FKSphereElem& E = Agg.SphereElems[i];
					if (!FMath::IsFinite(E.Radius) || E.Radius <= 1.0e-4f || E.Center.ContainsNaN()) continue;
					const float ScaledRadius = E.Radius * static_cast<float>(BoneScale.GetAbsMin());
					if (!FMath::IsFinite(ScaledRadius) || ScaledRadius <= 1.0e-4f) continue;
					FColliderPrimitiveInstance P;
					P.Kind = EColliderShapeKind::Sphere;
					P.PrimitiveTypeName = TEXT("Sphere");
					P.PrimitiveIndex = i;
					P.BoneIndex = BoneIdx;
					P.BoneName = BS->BoneName;
					P.SourceAssetName = PAName;
					P.bIsCompanion = bIsCompanion;
					P.CenterCS = BoneTM.TransformPosition(E.Center);
					P.ElemCS = FTransform(BoneTM.GetRotation(), P.CenterCS);
					P.P0CS = P.CenterCS;
					P.P1CS = P.CenterCS;
					P.Radius0 = ScaledRadius;
					P.Radius1 = ScaledRadius;
					P.BoundsCS = FBox(P.CenterCS - FVector(P.Radius0), P.CenterCS + FVector(P.Radius0));
					PopulatePrimitiveSurfaceSamples(P);
					OutPrims.Add(MoveTemp(P));
				}

				for (int32 i = 0; i < Agg.SphylElems.Num(); ++i)
				{
					const FKSphylElem& E = Agg.SphylElems[i];
					if (!FMath::IsFinite(E.Radius) || !FMath::IsFinite(E.Length) || E.Radius <= 1.0e-4f || E.Center.ContainsNaN() || E.Rotation.ContainsNaN()) continue;
					// Matches UE 5.9 BodySetup.cpp:2267-2274 & ChaosClothingSimulationCollider.cpp:681 (preserving negative-scale Z sign!)
					const FKSphylElem Scaled = E.GetFinalScaled(BoneScale, FTransform::Identity);
					const FTransform ElemTM = E.GetTransform() * BoneTM;
					const FVector Origin = ElemTM.GetLocation();
					FVector ZAxis = BoneTM.TransformVector(E.Rotation.RotateVector(FVector::ZAxisVector)).GetSafeNormal();
					if (ZAxis.IsNearlyZero()) ZAxis = ElemTM.GetUnitAxis(EAxis::Z);
					const double HalfLen = 0.5 * static_cast<double>(FMath::Max(Scaled.Length, 0.0f));
					FColliderPrimitiveInstance P;
					P.Kind = EColliderShapeKind::Sphyl;
					P.PrimitiveTypeName = TEXT("Sphyl");
					P.PrimitiveIndex = i;
					P.BoneIndex = BoneIdx;
					P.BoneName = BS->BoneName;
					P.SourceAssetName = PAName;
					P.bIsCompanion = bIsCompanion;
					P.ElemCS = FTransform(ElemTM.GetRotation(), Origin);
					P.CenterCS = Origin;
					P.AxisCS = ZAxis;
					P.CylinderLength = FMath::Max(Scaled.Length, 0.0f);
					P.Radius0 = FMath::Max(Scaled.Radius, 0.01f);
					P.Radius1 = P.Radius0;
					P.P0CS = Origin + ZAxis * HalfLen;
					P.P1CS = Origin - ZAxis * HalfLen;
					P.BoundsCS = FBox(P.P0CS.ComponentMin(P.P1CS) - FVector(P.Radius0), P.P0CS.ComponentMax(P.P1CS) + FVector(P.Radius0));
					PopulatePrimitiveSurfaceSamples(P);
					OutPrims.Add(MoveTemp(P));
				}

				for (int32 i = 0; i < Agg.TaperedCapsuleElems.Num(); ++i)
				{
					const FKTaperedCapsuleElem& E = Agg.TaperedCapsuleElems[i];
					if (!FMath::IsFinite(E.Radius0) || !FMath::IsFinite(E.Radius1) || !FMath::IsFinite(E.Length) ||
						FMath::Max(E.Radius0, E.Radius1) <= 1.0e-4f || E.Center.ContainsNaN() || E.Rotation.ContainsNaN()) continue;
					// Matches UE 5.9 PhysDrawing.cpp:197-198, 514-520 & ChaosClothingSimulationCollider.cpp:681:
					// TopEnd (+HalfLen along signed BoneTM-transformed +Z) = Radius0, BottomEnd (-HalfLen) = Radius1.
					const FKTaperedCapsuleElem Scaled = E.GetFinalScaled(BoneScale, FTransform::Identity);
					const FTransform ElemTM = E.GetTransform() * BoneTM;
					const FVector Origin = ElemTM.GetLocation();
					FVector ZAxis = BoneTM.TransformVector(E.Rotation.RotateVector(FVector::ZAxisVector)).GetSafeNormal();
					if (ZAxis.IsNearlyZero()) ZAxis = ElemTM.GetUnitAxis(EAxis::Z);
					const double HalfLen = 0.5 * static_cast<double>(FMath::Max(Scaled.Length, 0.0f));
					FColliderPrimitiveInstance P;
					P.Kind = EColliderShapeKind::TaperedCapsule;
					P.PrimitiveTypeName = TEXT("TaperedCapsule");
					P.PrimitiveIndex = i;
					P.BoneIndex = BoneIdx;
					P.BoneName = BS->BoneName;
					P.SourceAssetName = PAName;
					P.bIsCompanion = bIsCompanion;
					P.ElemCS = FTransform(ElemTM.GetRotation(), Origin);
					P.CenterCS = Origin;
					P.AxisCS = ZAxis;
					P.CylinderLength = FMath::Max(Scaled.Length, 0.0f);
					P.Radius0 = FMath::Max(Scaled.Radius0, 0.01f);
					P.Radius1 = FMath::Max(Scaled.Radius1, 0.01f);
					P.P0CS = Origin + ZAxis * HalfLen;
					P.P1CS = Origin - ZAxis * HalfLen;
					const double MaxR = FMath::Max(P.Radius0, P.Radius1);
					P.BoundsCS = FBox(P.P0CS.ComponentMin(P.P1CS) - FVector(MaxR), P.P0CS.ComponentMax(P.P1CS) + FVector(MaxR));
					PopulatePrimitiveSurfaceSamples(P);
					OutPrims.Add(MoveTemp(P));
				}

				for (int32 i = 0; i < Agg.BoxElems.Num(); ++i)
				{
					const FKBoxElem& E = Agg.BoxElems[i];
					if (!FMath::IsFinite(E.X) || !FMath::IsFinite(E.Y) || !FMath::IsFinite(E.Z) || E.Center.ContainsNaN() || E.Rotation.ContainsNaN()) continue;
					const FTransform ElemTM = E.GetTransform() * BoneTM;
					const FVector Origin = ElemTM.GetLocation();
					const FVector HalfExt = 0.5 * FVector(FMath::Abs(E.X), FMath::Abs(E.Y), FMath::Abs(E.Z)) * BoneScale.GetAbs();
					if (HalfExt.GetMax() <= 1.0e-4) continue;
					FColliderPrimitiveInstance P;
					P.Kind = EColliderShapeKind::Box;
					P.PrimitiveTypeName = TEXT("Box");
					P.PrimitiveIndex = i;
					P.BoneIndex = BoneIdx;
					P.BoneName = BS->BoneName;
					P.SourceAssetName = PAName;
					P.bIsCompanion = bIsCompanion;
					P.ElemCS = FTransform(ElemTM.GetRotation(), Origin);
					P.CenterCS = Origin;
					P.AxisCS = ElemTM.GetUnitAxis(EAxis::Z);
					P.BoxHalfExtents = HalfExt;
					P.Radius0 = static_cast<float>(HalfExt.GetMax());
					P.Radius1 = P.Radius0;
					P.P0CS = Origin + P.AxisCS * HalfExt.Z;
					P.P1CS = Origin - P.AxisCS * HalfExt.Z;
					FBox B(ForceInit);
					PopulatePrimitiveSurfaceSamples(P);
					for (const FVector& S : P.SurfaceSamplesCS) B += S;
					P.BoundsCS = B;
					OutPrims.Add(MoveTemp(P));
				}

				for (int32 i = 0; i < Agg.ConvexElems.Num(); ++i)
				{
					const FKConvexElem& E = Agg.ConvexElems[i];
					if (E.VertexData.Num() < 4 || E.GetTransform().ContainsNaN()) continue;
					const FTransform ElemTM = E.GetTransform() * BoneTM;
					if (ElemTM.ContainsNaN()) continue;
					FColliderPrimitiveInstance P;
					P.Kind = EColliderShapeKind::Convex;
					P.PrimitiveTypeName = TEXT("Convex");
					P.PrimitiveIndex = i;
					P.BoneIndex = BoneIdx;
					P.BoneName = BS->BoneName;
					P.SourceAssetName = PAName;
					P.bIsCompanion = bIsCompanion;
					P.ConvexVertsCS.Reserve(E.VertexData.Num());
					FBox B(ForceInit);
					FVector SumP = FVector::ZeroVector;
					bool bHasBadVert = false;
					for (const FVector& V : E.VertexData)
					{
						if (V.ContainsNaN()) { bHasBadVert = true; break; }
						const FVector Vcs = ElemTM.TransformPosition(V);
						if (Vcs.ContainsNaN()) { bHasBadVert = true; break; }
						P.ConvexVertsCS.Add(Vcs);
						B += Vcs;
						SumP += Vcs;
					}
					if (bHasBadVert || P.ConvexVertsCS.Num() < 4) continue;
					P.ConvexIndices = (E.IndexData.Num() >= 12) ? E.IndexData : E.GetChaosConvexIndices();
					P.CenterCS = SumP / static_cast<double>(P.ConvexVertsCS.Num());
					P.ElemCS = FTransform(ElemTM.GetRotation(), P.CenterCS);
					P.AxisCS = ElemTM.GetUnitAxis(EAxis::Z);
					P.BoundsCS = B;
					P.Radius0 = static_cast<float>(B.GetExtent().GetMax());
					P.Radius1 = P.Radius0;
					P.P0CS = P.CenterCS;
					P.P1CS = P.CenterCS;
					PopulatePrimitiveSurfaceSamples(P);
					OutPrims.Add(MoveTemp(P));
				}
			}
		}

		static bool TryEvaluateAnimFrameBoneCS(
			USkeletalMesh* SkelMesh,
			UAnimSequenceBase* AnimAsset,
			float TimeSec,
			const TArray<FTransform>& RefCS,
			TArray<FTransform>& OutBoneCS)
		{
			if (!SkelMesh || !IsValid(AnimAsset) ||
				AnimAsset->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject))
			{
				return false;
			}
			// UE 5.9 AnimMontage.h:782 overrides GetAnimationPose with check(false), and UAnimSequenceBase is PURE_VIRTUAL.
			// Only evaluate concrete sequence/composite/streamable classes, and reject additive assets (including additive UAnimComposite!).
			if (!AnimAsset->IsA<UAnimSequence>() &&
				!AnimAsset->IsA<UAnimComposite>() &&
				!AnimAsset->IsA<UAnimStreamable>())
			{
				return false;
			}
			if (AnimAsset->IsValidAdditive())
			{
				return false;
			}
			USkeleton* MeshSkel = SkelMesh->GetSkeleton();
			USkeleton* AnimSkel = AnimAsset->GetSkeleton();
			if (!MeshSkel || !AnimSkel) return false;
#if WITH_EDITORONLY_DATA
			if (!MeshSkel->IsCompatibleForRuntime(AnimSkel))
			{
				return false;
			}
#else
			if (MeshSkel != AnimSkel && !AnimSkel->IsCompatibleMesh(SkelMesh))
			{
				return false;
			}
#endif

			const FReferenceSkeleton& RefSkel = SkelMesh->GetRefSkeleton();
			const int32 NumBones = RefSkel.GetNum();
			TArray<FBoneIndexType> RequiredBones;
			RequiredBones.Reserve(NumBones);
			for (int32 b = 0; b < NumBones; ++b) RequiredBones.Add(static_cast<FBoneIndexType>(b));

			FBoneContainer BoneContainer;
			BoneContainer.InitializeTo(RequiredBones, UE::Anim::FCurveFilterSettings(UE::Anim::ECurveFilterMode::None), *SkelMesh);
			if (!BoneContainer.IsValid()) return false;

			FMemMark MemMark(FMemStack::Get());
			FCompactPose CompactPose;
			CompactPose.SetBoneContainer(&BoneContainer);
			CompactPose.ResetToRefPose();
			FBlendedCurve Curve;
			Curve.InitFrom(BoneContainer);
			UE::Anim::FStackAttributeContainer Attributes;
			FAnimationPoseData PoseData(CompactPose, Curve, Attributes);

			const float ClampedT = FMath::Clamp(TimeSec, 0.0f, FMath::Max(AnimAsset->GetPlayLength(), 0.0f));
			FAnimExtractContext ExtractCtx(static_cast<double>(ClampedT), /*bExtractRootMotion=*/false);
			AnimAsset->GetAnimationPose(PoseData, ExtractCtx);

			const TArray<FTransform>& RefLocal = RefSkel.GetRefBonePose();
			TArray<FTransform> LocalPose = RefLocal;
			if (LocalPose.Num() < NumBones)
			{
				LocalPose.SetNum(NumBones);
			}
			for (FCompactPoseBoneIndex CI(0); CI < CompactPose.GetNumBones(); ++CI)
			{
				const FMeshPoseBoneIndex MI = BoneContainer.MakeMeshPoseIndex(CI);
				if (MI.IsValid() && LocalPose.IsValidIndex(MI.GetInt()) && !CompactPose[CI].ContainsNaN())
				{
					LocalPose[MI.GetInt()] = CompactPose[CI];
				}
			}

			OutBoneCS.SetNum(NumBones);
			for (int32 b = 0; b < NumBones; ++b)
			{
				const int32 P = RefSkel.GetParentIndex(b);
				OutBoneCS[b] = (P != INDEX_NONE && P < b) ? (LocalPose[b] * OutBoneCS[P]) : LocalPose[b];
				if (OutBoneCS[b].ContainsNaN() && RefCS.IsValidIndex(b))
				{
					OutBoneCS[b] = RefCS[b];
				}
				OutBoneCS[b].NormalizeRotation();
			}
			return true;
		}

		static void ComputeSkinnedPositions(
			const FExtractedSurfaceMesh& Mesh,
			const TArray<FMatrix44f>& RefBasesInv,
			const TArray<FTransform>& BoneCS,
			TArray<FVector3f>& OutPositions,
			TArray<FVector3f>& OutNormals)
		{
			const int32 NumBones = FMath::Min(RefBasesInv.Num(), BoneCS.Num());
			TArray<FMatrix44f> RefToLocals;
			RefToLocals.SetNumUninitialized(NumBones);
			for (int32 b = 0; b < NumBones; ++b)
			{
				RefToLocals[b] = RefBasesInv[b] * FMatrix44f(BoneCS[b].ToMatrixWithScale());
			}

			const int32 NumVerts = Mesh.RestPositions.Num();
			OutPositions.SetNumUninitialized(NumVerts);
			const bool bHasRestNormals = (Mesh.RestVertexNormals.Num() == NumVerts);
			OutNormals.SetNumUninitialized(bHasRestNormals ? NumVerts : 0);
			for (int32 v = 0; v < NumVerts; ++v)
			{
				if (!Mesh.ValidVertexMask[v] || Mesh.Influences[v].Num() == 0)
				{
					OutPositions[v] = Mesh.RestPositions[v];
					if (bHasRestNormals) OutNormals[v] = Mesh.RestVertexNormals[v];
					continue;
				}
				FVector3f Acc = FVector3f::ZeroVector;
				FVector3f NAcc = FVector3f::ZeroVector;
				float WSum = 0.0f;
				for (const FBoneWeightPair& BW : Mesh.Influences[v])
				{
					if (RefToLocals.IsValidIndex(BW.BoneIndex) && BW.Weight > 0.0f)
					{
						Acc += RefToLocals[BW.BoneIndex].TransformPosition(Mesh.RestPositions[v]) * BW.Weight;
						if (bHasRestNormals && !Mesh.RestVertexNormals[v].IsNearlyZero())
						{
							NAcc += RefToLocals[BW.BoneIndex].TransformVector(Mesh.RestVertexNormals[v]) * BW.Weight;
						}
						WSum += BW.Weight;
					}
				}
				OutPositions[v] = (WSum > 1.0e-4f) ? (Acc / WSum) : Mesh.RestPositions[v];
				if (bHasRestNormals)
				{
					OutNormals[v] = NAcc.GetSafeNormal();
				}
			}
		}

		struct FColoredDot3D
		{
			FVector Pos;
			FColor Color;
			int32 RadiusPx = 2;
		};

		static void RenderOrthoColliderPanel(
			const TArray<FVector3f>& Positions,
			const TArray<uint32>& Indices,
			const TArray<FColoredDot3D>& ColliderDots,
			const FBox& ViewBounds,
			const FVector& CamFwd,
			const FVector& CamRight,
			const FVector& CamUp,
			int32 Res,
			const FString& HeaderText,
			const FString& SubText,
			TArray<FColor>& OutPanel)
		{
			OutPanel.Init(FColor(22, 24, 30, 255), Res * Res);
			TArray<float> ZBuf;
			ZBuf.Init(-FLT_MAX, Res * Res);

			const FVector Center = ViewBounds.IsValid ? ViewBounds.GetCenter() : FVector::ZeroVector;
			const FVector Ext = ViewBounds.IsValid ? ViewBounds.GetExtent() : FVector(50.0);
			const double HalfW = FMath::Max(
				FMath::Abs(CamRight.X) * Ext.X + FMath::Abs(CamRight.Y) * Ext.Y + FMath::Abs(CamRight.Z) * Ext.Z,
				10.0) * 1.18;
			const double HalfH = FMath::Max(
				FMath::Abs(CamUp.X) * Ext.X + FMath::Abs(CamUp.Y) * Ext.Y + FMath::Abs(CamUp.Z) * Ext.Z,
				10.0) * 1.24;
			const double HalfSpan = FMath::Max(HalfW, HalfH);
			const double InvSpan = 1.0 / (2.0 * HalfSpan);
			const int32 PadTop = 30;
			const int32 DrawH = FMath::Max(Res - PadTop - 8, 16);

			auto ProjectPt = [&](const FVector& P, float& OutX, float& OutY, float& OutZ) -> bool
			{
				if (P.ContainsNaN()) return false;
				const FVector Rel = P - Center;
				const double u = FVector::DotProduct(Rel, CamRight) * InvSpan + 0.5;
				const double v = 0.5 - FVector::DotProduct(Rel, CamUp) * InvSpan;
				OutX = static_cast<float>(u * static_cast<double>(Res - 1));
				OutY = static_cast<float>(static_cast<double>(PadTop) + v * static_cast<double>(DrawH - 1));
				OutZ = static_cast<float>(-FVector::DotProduct(Rel, CamFwd)); // larger = closer to camera
				return FMath::IsFinite(OutX) && FMath::IsFinite(OutY) && FMath::IsFinite(OutZ);
			};

			// 1. Software rasterize clay skin mesh
			const int32 NumVerts = Positions.Num();
			for (int32 i = 0; i + 2 < Indices.Num(); i += 3)
			{
				const uint32 i0 = Indices[i], i1 = Indices[i + 1], i2 = Indices[i + 2];
				if (i0 >= static_cast<uint32>(NumVerts) || i1 >= static_cast<uint32>(NumVerts) || i2 >= static_cast<uint32>(NumVerts)) continue;
				const FVector P0(Positions[i0]), P1(Positions[i1]), P2(Positions[i2]);
				float x0, y0, z0, x1, y1, z1, x2, y2, z2;
				if (!ProjectPt(P0, x0, y0, z0) || !ProjectPt(P1, x1, y1, z1) || !ProjectPt(P2, x2, y2, z2)) continue;

				const int32 MinX = FMath::Clamp(FMath::FloorToInt(FMath::Min3(x0, x1, x2)), 0, Res - 1);
				const int32 MaxX = FMath::Clamp(FMath::CeilToInt(FMath::Max3(x0, x1, x2)), 0, Res - 1);
				const int32 MinY = FMath::Clamp(FMath::FloorToInt(FMath::Min3(y0, y1, y2)), PadTop, Res - 1);
				const int32 MaxY = FMath::Clamp(FMath::CeilToInt(FMath::Max3(y0, y1, y2)), PadTop, Res - 1);
				const float Area = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0);
				if (FMath::Abs(Area) < 1.0e-4f) continue;
				const float InvArea = 1.0f / Area;

				FVector FN = FVector::CrossProduct(P2 - P0, P1 - P0).GetSafeNormal();
				if (FN.IsNearlyZero()) FN = -CamFwd;
				if (FVector::DotProduct(FN, -CamFwd) < 0.0) FN = -FN;
				const FColor BaseCol = ShadeClayNormal(FN, CamFwd, CamRight, CamUp);
				// Subtle desaturated clay so collider heat pops cleanly
				const FColor ClayCol(
					static_cast<uint8>(BaseCol.R * 0.72f),
					static_cast<uint8>(BaseCol.G * 0.74f),
					static_cast<uint8>(BaseCol.B * 0.78f),
					255);

				for (int32 py = MinY; py <= MaxY; ++py)
				{
					const float fy = static_cast<float>(py) + 0.5f;
					for (int32 px = MinX; px <= MaxX; ++px)
					{
						const float fx = static_cast<float>(px) + 0.5f;
						const float w0 = ((x1 - fx) * (y2 - fy) - (y1 - fy) * (x2 - fx)) * InvArea;
						const float w1 = ((x2 - fx) * (y0 - fy) - (y2 - fy) * (x0 - fx)) * InvArea;
						const float w2 = 1.0f - w0 - w1;
						if (w0 >= -1.0e-4f && w1 >= -1.0e-4f && w2 >= -1.0e-4f)
						{
							const float Z = w0 * z0 + w1 * z1 + w2 * z2;
							const int32 PixIdx = py * Res + px;
							if (Z > ZBuf[PixIdx])
							{
								ZBuf[PixIdx] = Z;
								OutPanel[PixIdx] = ClayCol;
							}
						}
					}
				}
			}

			// 2. Overlay collider surface heat dots (alpha-blended over clay when recessed, opaque when protruding!)
			for (const FColoredDot3D& Dot : ColliderDots)
			{
				float px, py, pz;
				if (!ProjectPt(Dot.Pos, px, py, pz)) continue;
				const int32 cx = FMath::RoundToInt(px);
				const int32 cy = FMath::RoundToInt(py);
				const int32 R = FMath::Clamp(Dot.RadiusPx, 1, 4);
				for (int32 dy = -R; dy <= R; ++dy)
				{
					const int32 iy = cy + dy;
					if (iy < PadTop || iy >= Res) continue;
					for (int32 dx = -R; dx <= R; ++dx)
					{
						if (dx * dx + dy * dy > R * R) continue;
						const int32 ix = cx + dx;
						if (ix < 0 || ix >= Res) continue;
						const int32 PixIdx = iy * Res + ix;
						const bool bInFront = (pz >= ZBuf[PixIdx] - 2.5f);
						const float Alpha = bInFront ? (static_cast<float>(Dot.Color.A) / 255.0f) : 0.35f;
						const FColor& Dst = OutPanel[PixIdx];
						OutPanel[PixIdx] = FColor(
							static_cast<uint8>(FMath::Clamp(FMath::RoundToInt(Dst.R * (1.0f - Alpha) + Dot.Color.R * Alpha), 0, 255)),
							static_cast<uint8>(FMath::Clamp(FMath::RoundToInt(Dst.G * (1.0f - Alpha) + Dot.Color.G * Alpha), 0, 255)),
							static_cast<uint8>(FMath::Clamp(FMath::RoundToInt(Dst.B * (1.0f - Alpha) + Dot.Color.B * Alpha), 0, 255)),
							255);
					}
				}
			}

			// Header banner
			for (int32 y = 0; y < PadTop; ++y)
			{
				for (int32 x = 0; x < Res; ++x)
				{
					OutPanel[y * Res + x] = FColor(16, 18, 24, 255);
				}
			}
			DrawBitmapText(OutPanel, Res, Res, HeaderText, 6, 4, FColor(240, 244, 252, 255), 1);
			if (!SubText.IsEmpty())
			{
				DrawBitmapText(OutPanel, Res, Res, SubText, 6, 16, FColor(175, 195, 220, 255), 1);
			}
		}
	} // namespace PhysicsAssetOpticsInternal

	FPhysicsAssetOpticsReport AuditPhysicsAssetColliders(
		UObject* TargetMeshOrComponent,
		UPhysicsAsset* OptionalPhysicsAssetOverride,
		UPhysicsAsset* OptionalCompanionPhysicsAsset,
		UAnimSequenceBase* OptionalAnimationAsset,
		const FPhysicsAssetOpticsConfig& Config,
		UObject* OptionalGarmentMeshOrComponent)
	{
		using namespace PhysicsAssetOpticsInternal;

		FPhysicsAssetOpticsReport Report;
		auto FailClosed = [&Report](const TCHAR* Code, const FString& Msg) -> FPhysicsAssetOpticsReport
		{
			Report.bPassed = false;
			Report.FailureCode = Code;
			Report.FailureCodes.AddUnique(Code);
			Report.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — PhysicsAssetOptics] FAIL (%s): %s"), Code, *Msg);
			return Report;
		};

		if (!IsValid(TargetMeshOrComponent) ||
			TargetMeshOrComponent->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject))
		{
			return FailClosed(TEXT("PHYSICS_ASSET_INVALID_TARGET"), TEXT("TargetMeshOrComponent is null, pending kill, or a CDO/archetype."));
		}

		USkeletalMeshComponent* SkelComp = Cast<USkeletalMeshComponent>(TargetMeshOrComponent);
		USkeletalMesh* SkelMesh = SkelComp ? SkelComp->GetSkeletalMeshAsset() : Cast<USkeletalMesh>(TargetMeshOrComponent);
		if (!SkelMesh)
		{
			return FailClosed(TEXT("PHYSICS_ASSET_INVALID_TARGET"), TEXT("Target must be a USkeletalMesh or USkeletalMeshComponent with an assigned SkeletalMesh."));
		}
		Report.TargetName = TargetMeshOrComponent->GetName();

		UPhysicsAsset* PrimaryPA = OptionalPhysicsAssetOverride;
		if (!PrimaryPA && SkelComp)
		{
			PrimaryPA = SkelComp->GetPhysicsAsset();
		}
		if (!PrimaryPA)
		{
			PrimaryPA = SkelMesh->GetPhysicsAsset();
		}
		if (!IsValid(PrimaryPA) || PrimaryPA->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject))
		{
			return FailClosed(TEXT("PHYSICS_ASSET_MISSING"), FString::Printf(TEXT("No valid UPhysicsAsset found on %s."), *Report.TargetName));
		}
		Report.PhysicsAssetName = PrimaryPA->GetName();

		UPhysicsAsset* CompanionPA = (IsValid(OptionalCompanionPhysicsAsset) &&
			!OptionalCompanionPhysicsAsset->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject) &&
			OptionalCompanionPhysicsAsset != PrimaryPA)
			? OptionalCompanionPhysicsAsset
			: nullptr;
		if (CompanionPA)
		{
			Report.CompanionPhysicsAssetName = CompanionPA->GetName();
		}

		// 1. Extract LOD skin surface mesh + active MorphTarget pre-skin deltas + RefSkeleton CS transforms
		FExtractedSurfaceMesh Mesh = ExtractSurfaceMesh(SkelMesh, FMath::Max(0, Config.ActiveLOD));
		if (!Mesh.bValid || Mesh.Indices.Num() < 3)
		{
			return FailClosed(TEXT("PHYSICS_ASSET_UNREADABLE_MESH"), FString::Printf(TEXT("Could not read LOD%d skin surface vertices/triangles from %s."), Config.ActiveLOD, *SkelMesh->GetName()));
		}
		Report.EvaluatedLod = Mesh.ActiveLOD;
		if (SkelComp)
		{
			Report.bAppliedActiveMorphTargets = ApplyActiveComponentMorphTargetsToMesh(SkelComp, SkelMesh, Mesh);
		}
		Report.bUsedHardwareRhi = (!GUsingNullRHI && GDynamicRHI != nullptr && FApp::CanEverRender());

		const FReferenceSkeleton& RefSkel = SkelMesh->GetRefSkeleton();
		const int32 NumBones = RefSkel.GetNum();
		const TArray<FTransform>& RefLocal = RefSkel.GetRefBonePose();
		TArray<FTransform> RefCS;
		RefCS.SetNum(NumBones);
		TArray<FMatrix44f> RefBasesInv;
		RefBasesInv.SetNum(NumBones);
		const TArray<FMatrix44f>& AssetInvBases = SkelMesh->GetRefBasesInvMatrix();
		for (int32 b = 0; b < NumBones; ++b)
		{
			const int32 P = RefSkel.GetParentIndex(b);
			RefCS[b] = (P != INDEX_NONE && P < b) ? (RefLocal[b] * RefCS[P]) : (RefLocal.IsValidIndex(b) ? RefLocal[b] : FTransform::Identity);
			RefCS[b].NormalizeRotation();
			RefBasesInv[b] = AssetInvBases.IsValidIndex(b)
				? AssetInvBases[b]
				: FMatrix44f(RefCS[b].ToMatrixWithScale()).Inverse();
		}

		FVector CharUp, CharLeft, CharFwd;
		DeriveSkeletonAxes(RefSkel, RefCS, CharUp, CharLeft, CharFwd);

		// 2. Extract rest-pose collider primitives (Primary PA + optional Companion PA)
		TArray<FColliderPrimitiveInstance> AllPrims;
		int32 PrimaryBodySetups = 0;
		int32 CompanionBodySetups = 0;
		ExtractPrimitivesForPhysicsAsset(PrimaryPA, /*bIsCompanion=*/false, RefSkel, RefCS, AllPrims, PrimaryBodySetups);
		const int32 PrimaryPrimCount = AllPrims.Num();
		if (CompanionPA)
		{
			ExtractPrimitivesForPhysicsAsset(CompanionPA, /*bIsCompanion=*/true, RefSkel, RefCS, AllPrims, CompanionBodySetups);
		}
		Report.AuditedBodySetupCount = PrimaryBodySetups + CompanionBodySetups;
		Report.AuditedPrimitiveCount = PrimaryPrimCount;
		Report.CompanionPrimitiveCount = AllPrims.Num() - PrimaryPrimCount;

		if (AllPrims.Num() == 0)
		{
			return FailClosed(TEXT("PHYSICS_ASSET_EMPTY"), FString::Printf(TEXT("UPhysicsAsset %s has zero valid collision primitives mapped to %s's skeleton."), *PrimaryPA->GetName(), *SkelMesh->GetName()));
		}

		const float SafeMaxProtrusionMm = FMath::Max(Config.MaxAllowedProtrusionMm, 0.5f);
		const float SafeMaxUncoveredMm = FMath::Max(Config.MaxAllowedUncoveredSkinMm, 1.0f);
		const float SafeMaxStepCliffMm = FMath::Max(Config.MaxAllowedStepCliffMm, 1.0f);
		const float SafeMaxMotionMidAirMm = FMath::Max(Config.MaxAllowedMotionMidAirMm, 2.0f);

		// 2b. Pre-extract optional garment rest surface (used both for garment-scoped coverage/concavity-bridge filtering and Step 6b Frame-0 traps)
		bool bHasGarmentScope = false;
		TArray<FVector3f> GarmentPos;
		TArray<FVector3f> GarmentNorm;
		TArray<uint32> GarmentIdx;
		FSurfaceTriGrid GarmentGrid;
		TArray<uint32> GarmentVisitStamp;
		uint32 GarmentCurStamp = 0u;
		float EffectiveGarmentThicknessCm = 0.5f;
		double GarmentMinZ = -DBL_MAX;
		double GarmentMaxZ = DBL_MAX;
		if (OptionalGarmentMeshOrComponent != nullptr)
		{
			if (!IsValid(OptionalGarmentMeshOrComponent) ||
				OptionalGarmentMeshOrComponent->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject))
			{
				return FailClosed(TEXT("PHYSICS_ASSET_INVALID_TARGET"), TEXT("OptionalGarmentMeshOrComponent is pending kill or a CDO/archetype."));
			}
			float ReflectedThicknessCm = 0.0f;
			FString ExtractedGarmentName;
			if (TryExtractGarmentRestSurfaceInBodyCS(
					OptionalGarmentMeshOrComponent, SkelComp, Mesh.ActiveLOD,
					GarmentPos, GarmentNorm, GarmentIdx, ReflectedThicknessCm, ExtractedGarmentName))
			{
				Report.GarmentTargetName = ExtractedGarmentName;
				EffectiveGarmentThicknessCm = (Config.ClothCollisionThicknessCm > 0.0f)
					? Config.ClothCollisionThicknessCm
					: ((ReflectedThicknessCm > 0.0f) ? ReflectedThicknessCm : 0.5f);
				BuildSurfaceTriGrid(GarmentPos, GarmentNorm, GarmentIdx, GarmentGrid);
				GarmentMinZ = DBL_MAX;
				GarmentMaxZ = -DBL_MAX;
				for (const FVector3f& GP : GarmentPos)
				{
					if (GP.ContainsNaN() || GP.GetAbsMax() >= 1.0e5f) continue;
					const double GZ = FVector::DotProduct(FVector(GP), CharUp);
					GarmentMinZ = FMath::Min(GarmentMinZ, GZ);
					GarmentMaxZ = FMath::Max(GarmentMaxZ, GZ);
				}
				bHasGarmentScope = (GarmentMaxZ > GarmentMinZ + 1.0);
			}
		}

		// 3. Build rest-pose surface triangle grid and audit every primitive's signed protrusion against real skin
		FSurfaceTriGrid RestGrid;
		BuildSurfaceTriGrid(Mesh.RestPositions, Mesh.RestVertexNormals, Mesh.Indices, RestGrid);
		TArray<uint32> VisitStamp;
		uint32 CurStamp = 0u;

		// Precompute 3.5 cm horizontal Z-slab outer 2D convex hulls (excluding arms/hands) so when auditing for a garment,
		// intentional concavity-spanning bridge capsules on axial torso/pelvis bones (e.g. inter-thigh groin skirt-apron bridges
		// and sternum cleavage canopies sitting strictly inside the slice's outer 2D convex hull!) are distinguished from
		// anterolateral / diagonal torso bulges.
		struct FBodyHorizSlabBounds
		{
			double MinLat = DBL_MAX, MaxLat = -DBL_MAX;
			double MinFwd = DBL_MAX, MaxFwd = -DBL_MAX;
			TArray<FVector2D> Pts2D;
			TArray<FVector2D> Hull2D;
		};
		auto Cross2D = [](const FVector2D& O, const FVector2D& A, const FVector2D& B) -> double
		{
			return (A.X - O.X) * (B.Y - O.Y) - (A.Y - O.Y) * (B.X - O.X);
		};
		auto BuildConvexHull2D = [&](TArray<FVector2D>& Pts, TArray<FVector2D>& OutHull)
		{
			OutHull.Reset();
			if (Pts.Num() < 3) return;
			Pts.Sort([](const FVector2D& A, const FVector2D& B)
			{
				return (FMath::Abs(A.X - B.X) > 1.0e-7) ? (A.X < B.X) : (A.Y < B.Y);
			});
			TArray<FVector2D> Lower, Upper;
			for (const FVector2D& P : Pts)
			{
				while (Lower.Num() >= 2 && Cross2D(Lower[Lower.Num() - 2], Lower.Last(), P) <= 0.0) Lower.Pop(EAllowShrinking::No);
				Lower.Add(P);
			}
			for (int32 i = Pts.Num() - 1; i >= 0; --i)
			{
				const FVector2D& P = Pts[i];
				while (Upper.Num() >= 2 && Cross2D(Upper[Upper.Num() - 2], Upper.Last(), P) <= 0.0) Upper.Pop(EAllowShrinking::No);
				Upper.Add(P);
			}
			if (Lower.Num() > 0) Lower.Pop(EAllowShrinking::No);
			if (Upper.Num() > 0) Upper.Pop(EAllowShrinking::No);
			OutHull = MoveTemp(Lower);
			OutHull.Append(Upper);
		};
		double BodyMinZ = DBL_MAX, BodyMaxZ = -DBL_MAX;
		FVector BodyMidOrigin = RestGrid.Bounds.IsValid ? RestGrid.Bounds.GetCenter() : FVector::ZeroVector;
		for (int32 b = 0; b < NumBones; ++b)
		{
			const TArray<FString> BToks = TokenizeName(RefSkel.GetBoneName(b));
			if (HasAnyToken(BToks, { TEXT("pelvis"), TEXT("hips"), TEXT("spine") }))
			{
				BodyMidOrigin = RefCS[b].GetLocation();
				break;
			}
		}
		TBitArray<> IsArmOrHandBone(false, FMath::Max(NumBones, 1));
		for (int32 b = 0; b < NumBones; ++b)
		{
			const TArray<FString> BToks = TokenizeName(RefSkel.GetBoneName(b));
			if (HasAnyToken(BToks, { TEXT("upperarm"), TEXT("lowerarm"), TEXT("forearm"), TEXT("hand"), TEXT("wrist"), TEXT("thumb"), TEXT("index"), TEXT("middle"), TEXT("ring"), TEXT("pinky"), TEXT("finger") }))
			{
				IsArmOrHandBone[b] = true;
			}
		}
		for (int32 v = 0; v < Mesh.RestPositions.Num(); ++v)
		{
			if (!Mesh.ValidVertexMask[v]) continue;
			const FVector3f& Pf = Mesh.RestPositions[v];
			if (Pf.ContainsNaN() || Pf.GetAbsMax() >= 1.0e5f) continue;
			const double Z = FVector::DotProduct(FVector(Pf), CharUp);
			BodyMinZ = FMath::Min(BodyMinZ, Z);
			BodyMaxZ = FMath::Max(BodyMaxZ, Z);
		}
		constexpr double SlabHCm = 3.5;
		const int32 NumBodySlabs = (BodyMaxZ > BodyMinZ + 1.0)
			? FMath::Clamp(FMath::CeilToInt((BodyMaxZ - BodyMinZ) / SlabHCm) + 1, 4, 96)
			: 0;
		TArray<FBodyHorizSlabBounds> BodySlabs;
		BodySlabs.SetNum(NumBodySlabs);
		if (NumBodySlabs > 0)
		{
			for (int32 v = 0; v < Mesh.RestPositions.Num(); ++v)
			{
				if (!Mesh.ValidVertexMask[v]) continue;
				if (Mesh.Influences[v].Num() > 0 && IsArmOrHandBone.IsValidIndex(Mesh.Influences[v][0].BoneIndex) && IsArmOrHandBone[Mesh.Influences[v][0].BoneIndex])
				{
					continue;
				}
				const FVector3f& Pf = Mesh.RestPositions[v];
				if (Pf.ContainsNaN() || Pf.GetAbsMax() >= 1.0e5f) continue;
				const FVector P(Pf);
				const double Z = FVector::DotProduct(P, CharUp);
				const int32 SIdx = FMath::Clamp(FMath::FloorToInt((Z - BodyMinZ) / SlabHCm), 0, NumBodySlabs - 1);
				const FVector Rel = P - BodyMidOrigin;
				const double Lat = FVector::DotProduct(Rel, CharLeft);
				const double Fwd = FVector::DotProduct(Rel, CharFwd);
				FBodyHorizSlabBounds& SB = BodySlabs[SIdx];
				SB.MinLat = FMath::Min(SB.MinLat, Lat);
				SB.MaxLat = FMath::Max(SB.MaxLat, Lat);
				SB.MinFwd = FMath::Min(SB.MinFwd, Fwd);
				SB.MaxFwd = FMath::Max(SB.MaxFwd, Fwd);
				SB.Pts2D.Add(FVector2D(Lat, Fwd));
			}
			for (FBodyHorizSlabBounds& SB : BodySlabs)
			{
				BuildConvexHull2D(SB.Pts2D, SB.Hull2D);
			}
		}
		const double BridgeGarmentMarginCm = FMath::Max(static_cast<double>(EffectiveGarmentThicknessCm) * 3.0, 4.5);

		// Aperture-aware sternum bridge detection: compute the garment's actual 3D anterior-medial neckline rim elevation
		// (strictly on the anterior chest corridor |Lat| <= SternumCorridorHalfLatCm, Fwd >= ChestMidFwd) so a PP_SternumBridge
		// collider protruding into an open low-cut scoop/V-neck aperture above the fabric rim is caught instead of exempted!
		double ChestHalfLatCm = 12.0;
		double ChestMidFwd = 0.0;
		{
			TArray<double> UpperHalfLats, UpperMidFwds;
			const double UpperBandLo = bHasGarmentScope
				? FMath::Max(BodyMinZ + 0.50 * FMath::Max(BodyMaxZ - BodyMinZ, 10.0), GarmentMinZ + 0.40 * FMath::Max(GarmentMaxZ - GarmentMinZ, 10.0))
				: (BodyMinZ + 0.55 * FMath::Max(BodyMaxZ - BodyMinZ, 10.0));
			const double UpperBandHi = bHasGarmentScope ? GarmentMaxZ : (BodyMinZ + 0.90 * FMath::Max(BodyMaxZ - BodyMinZ, 10.0));
			for (int32 si = 0; si < NumBodySlabs; ++si)
			{
				const double SlabZ = BodyMinZ + (static_cast<double>(si) + 0.5) * SlabHCm;
				if (SlabZ < UpperBandLo || SlabZ > UpperBandHi) continue;
				const FBodyHorizSlabBounds& SB = BodySlabs[si];
				if (SB.MaxLat > SB.MinLat + 4.0 && SB.MaxFwd > SB.MinFwd + 2.0)
				{
					UpperHalfLats.Add(0.5 * (SB.MaxLat - SB.MinLat));
					UpperMidFwds.Add(0.5 * (SB.MinFwd + SB.MaxFwd));
				}
			}
			if (UpperHalfLats.Num() > 0)
			{
				UpperHalfLats.Sort();
				UpperMidFwds.Sort();
				ChestHalfLatCm = FMath::Max(UpperHalfLats[UpperHalfLats.Num() / 2], 5.0);
				ChestMidFwd = UpperMidFwds[UpperMidFwds.Num() / 2];
			}
		}
		const double SternumCorridorHalfLatCm = FMath::Clamp(ChestHalfLatCm * 0.28, 2.5, 6.5);
		// Torso-scale-invariant minimum drop below shoulder/collar peak GarmentMaxZ to distinguish a genuine
		// low-cut aperture (scoop / deep V / plunge, typically 7..18 cm below shoulder top) from an ordinary
		// closed crew-neck collar whose front jugular rim naturally dips 2..4.5 cm below the shoulder/back collar.
		const double MinLowCutApertureDropCm = FMath::Clamp(ChestHalfLatCm * 0.45, 5.5, 9.0);
		double DetectedAnteriorApertureZ = GarmentMaxZ;
		bool bDetectedAnteriorAperture = false;
		if (bHasGarmentScope && GarmentPos.Num() >= 8)
		{
			double MaxAntMedZ = -DBL_MAX;
			int32 AntMedCount = 0;
			int32 UpperLeftCount = 0;
			int32 UpperRightCount = 0;
			const double UpperQuarterZ = GarmentMinZ + 0.65 * (GarmentMaxZ - GarmentMinZ);
			for (const FVector3f& GPf : GarmentPos)
			{
				if (GPf.ContainsNaN() || GPf.GetAbsMax() >= 1.0e5f) continue;
				const FVector GP(GPf);
				const FVector Rel = GP - BodyMidOrigin;
				const double Lat = FVector::DotProduct(Rel, CharLeft);
				const double Fwd = FVector::DotProduct(Rel, CharFwd);
				const double GZ = FVector::DotProduct(GP, CharUp);
				if (Fwd >= ChestMidFwd)
				{
					if (FMath::Abs(Lat) <= SternumCorridorHalfLatCm)
					{
						MaxAntMedZ = FMath::Max(MaxAntMedZ, GZ);
						++AntMedCount;
					}
					else if (GZ >= UpperQuarterZ)
					{
						if (Lat > 0.0) ++UpperLeftCount;
						else ++UpperRightCount;
					}
				}
			}
			// Also clip anterior garment triangle edges against [-SternumCorridorHalfLatCm, +SternumCorridorHalfLatCm]
			// so coarse or sparse closed garments whose vertices straddle the sternum corridor without landing inside it
			// are NEVER falsely classified as open-front!
			for (int32 t = 0; t + 2 < GarmentIdx.Num(); t += 3)
			{
				const uint32 I0 = GarmentIdx[t];
				const uint32 I1 = GarmentIdx[t + 1];
				const uint32 I2 = GarmentIdx[t + 2];
				if (!GarmentPos.IsValidIndex(I0) || !GarmentPos.IsValidIndex(I1) || !GarmentPos.IsValidIndex(I2)) continue;
				const FVector3f& P0f = GarmentPos[I0];
				const FVector3f& P1f = GarmentPos[I1];
				const FVector3f& P2f = GarmentPos[I2];
				if (P0f.ContainsNaN() || P1f.ContainsNaN() || P2f.ContainsNaN() ||
					P0f.GetAbsMax() >= 1.0e5f || P1f.GetAbsMax() >= 1.0e5f || P2f.GetAbsMax() >= 1.0e5f)
				{
					continue;
				}
				const FVector Pts[3] = { FVector(P0f), FVector(P1f), FVector(P2f) };
				double Lats[3], Fwds[3], GZs[3];
				for (int32 k = 0; k < 3; ++k)
				{
					const FVector Rel = Pts[k] - BodyMidOrigin;
					Lats[k] = FVector::DotProduct(Rel, CharLeft);
					Fwds[k] = FVector::DotProduct(Rel, CharFwd);
					GZs[k] = FVector::DotProduct(Pts[k], CharUp);
				}
				if (FMath::Max3(Fwds[0], Fwds[1], Fwds[2]) < ChestMidFwd) continue;
				for (int32 e = 0; e < 3; ++e)
				{
					const int32 n = (e + 1) % 3;
					const double LA = Lats[e], LB = Lats[n];
					if (FMath::Min(LA, LB) > SternumCorridorHalfLatCm || FMath::Max(LA, LB) < -SternumCorridorHalfLatCm) continue;
					// Clip edge [e -> n] to Lat in [-SternumCorridorHalfLatCm, +SternumCorridorHalfLatCm]
					double TLo = 0.0, THi = 1.0;
					const double DL = LB - LA;
					if (FMath::Abs(DL) > 1.0e-6)
					{
						double T0 = (-SternumCorridorHalfLatCm - LA) / DL;
						double T1 = (SternumCorridorHalfLatCm - LA) / DL;
						if (T0 > T1) Swap(T0, T1);
						TLo = FMath::Max(TLo, T0);
						THi = FMath::Min(THi, T1);
					}
					if (TLo <= THi + 1.0e-6)
					{
						const double ClampedLo = FMath::Clamp(TLo, 0.0, 1.0);
						const double ClampedHi = FMath::Clamp(THi, 0.0, 1.0);
						const double FwdLo = FMath::Lerp(Fwds[e], Fwds[n], ClampedLo);
						const double FwdHi = FMath::Lerp(Fwds[e], Fwds[n], ClampedHi);
						if (FwdLo >= ChestMidFwd)
						{
							MaxAntMedZ = FMath::Max(MaxAntMedZ, FMath::Lerp(GZs[e], GZs[n], ClampedLo));
							++AntMedCount;
						}
						if (FwdHi >= ChestMidFwd)
						{
							MaxAntMedZ = FMath::Max(MaxAntMedZ, FMath::Lerp(GZs[e], GZs[n], ClampedHi));
							++AntMedCount;
						}
					}
				}
			}
			if (AntMedCount > 0)
			{
				DetectedAnteriorApertureZ = MaxAntMedZ;
				bDetectedAnteriorAperture = (GarmentMaxZ - DetectedAnteriorApertureZ >= MinLowCutApertureDropCm);
			}
			else if (UpperLeftCount >= 2 && UpperRightCount >= 2)
			{
				// Truly open bilateral front (vest / bikini / open jacket with both L & R upper anterior panels and zero medial triangles)
				DetectedAnteriorApertureZ = GarmentMinZ;
				bDetectedAnteriorAperture = true;
			}
			Report.bDetectedAnteriorNecklineAperture = bDetectedAnteriorAperture;
			Report.DetectedAnteriorNecklineApertureZCm = static_cast<float>(DetectedAnteriorApertureZ);
		}
		const double SafeMaxBridgeAboveApertureCm = (Config.MaxAllowedSternumBridgeAboveApertureMm > 0.0f)
			? (static_cast<double>(Config.MaxAllowedSternumBridgeAboveApertureMm) * 0.1)
			: DBL_MAX;

		auto EvaluateConcavityBridgeSample = [&](const FName BoneName, const FVector& SampleCS, bool bHasProtrusionMm, float ProtrusionMm, bool& bOutExposedAboveAperture, float& OutExposedMm) -> bool
		{
			bOutExposedAboveAperture = false;
			OutExposedMm = 0.0f;
			if (!bHasGarmentScope || NumBodySlabs <= 0) return false;
			const double Z = FVector::DotProduct(SampleCS, CharUp);
			if (Z < GarmentMinZ - BridgeGarmentMarginCm || Z > GarmentMaxZ + BridgeGarmentMarginCm)
			{
				return false;
			}
			const TArray<FString> BToks = TokenizeName(BoneName);
			const bool bIsUpperChestBridgeBone = HasAnyStemToken(BToks, { TEXT("spine"), TEXT("chest"), TEXT("torso"), TEXT("rib"), TEXT("clavicle"), TEXT("sternum"), TEXT("bridge") });
			const bool bIsAxialBridgeBone = bIsUpperChestBridgeBone || HasAnyStemToken(BToks, { TEXT("pelvis"), TEXT("hips"), TEXT("hip") });
			if (!bIsAxialBridgeBone) return false;
			int32 SIdx = FMath::Clamp(FMath::FloorToInt((Z - BodyMinZ) / SlabHCm), 0, NumBodySlabs - 1);
			if (BodySlabs[SIdx].Hull2D.Num() < 3)
			{
				if (BodySlabs.IsValidIndex(SIdx - 1) && BodySlabs[SIdx - 1].Hull2D.Num() >= 3) SIdx -= 1;
				else if (BodySlabs.IsValidIndex(SIdx + 1) && BodySlabs[SIdx + 1].Hull2D.Num() >= 3) SIdx += 1;
				else return false;
			}
			const FBodyHorizSlabBounds& SB = BodySlabs[SIdx];
			const FVector Rel = SampleCS - BodyMidOrigin;
			const double Lat = FVector::DotProduct(Rel, CharLeft);
			const double Fwd = FVector::DotProduct(Rel, CharFwd);
			if (Lat < SB.MinLat + 0.35 || Lat > SB.MaxLat - 0.35)
			{
				return false;
			}
			const FVector2D Pt(Lat, Fwd);
			const int32 M = SB.Hull2D.Num();
			bool bInsideHull = true;
			double MinEdgeDistSq = DBL_MAX;
			for (int32 i = 0; i < M; ++i)
			{
				const FVector2D& A = SB.Hull2D[i];
				const FVector2D& B = SB.Hull2D[(i + 1) % M];
				if (Cross2D(A, B, Pt) < -1.0e-6)
				{
					bInsideHull = false;
				}
				const FVector2D AB = B - A;
				const double LenSq = AB.SizeSquared();
				const double T = (LenSq > 1.0e-9) ? FMath::Clamp(FVector2D::DotProduct(Pt - A, AB) / LenSq, 0.0, 1.0) : 0.0;
				MinEdgeDistSq = FMath::Min(MinEdgeDistSq, FVector2D::DistSquared(Pt, A + AB * T));
			}
			// Sample sits strictly inside the local Z-slab's outer 2D convex hull, OR within <= 4.0 mm exterior tangency
			// ONLY when the local skin is genuinely recessed >= 3.5 mm behind the convex hull chord
			// (ProtrusionCm - MinEdgeDistCm >= 0.35 cm). On a convex upper-chest/manubrium slab where skin lies on the
			// convex hull itself, ProtrusionCm == MinEdgeDistCm (recess ~ 0), so a normal skin-fitted ribcage collider
			// can neither false-fire COLLIDER_STERNUM_BRIDGE_EXPOSED_ABOVE_APERTURE nor receive false bridge exemption.
			const bool bIsBridgeInsideHull = bInsideHull ||
				(bHasProtrusionMm && MinEdgeDistSq <= 0.40 * 0.40 &&
				 (static_cast<double>(ProtrusionMm) * 0.1 - FMath::Sqrt(MinEdgeDistSq)) >= 0.35);
			if (!bIsBridgeInsideHull)
			{
				return false;
			}
			// On low-cut / open-neckline tops, a sternum/chest bridge protruding anteriorly ABOVE the actual 3D anterior
			// neckline rim (where no cloth exists!) artificially props the collar rim off the chest — DO NOT exempt it!
			if (bDetectedAnteriorAperture && bIsUpperChestBridgeBone && Config.MaxAllowedSternumBridgeAboveApertureMm > 0.0f)
			{
				const double LocalMidFwd = 0.5 * (SB.MinFwd + SB.MaxFwd);
				if (Fwd >= LocalMidFwd &&
					FMath::Abs(Lat) <= SternumCorridorHalfLatCm * 1.15 &&
					Z > DetectedAnteriorApertureZ + SafeMaxBridgeAboveApertureCm)
				{
					bOutExposedAboveAperture = true;
					OutExposedMm = static_cast<float>((Z - DetectedAnteriorApertureZ) * 10.0);
					return false;
				}
			}
			return true;
		};
		auto IsAxialConcavityBridgeSample = [&](const FName BoneName, const FVector& SampleCS) -> bool
		{
			bool bUnusedExp = false;
			float UnusedMm = 0.0f;
			return EvaluateConcavityBridgeSample(BoneName, SampleCS, false, 0.0f, bUnusedExp, UnusedMm);
		};

		TArray<float> AllProtrusionSamplesMm;
		TArray<FPhysicsAssetColliderOffender> Offenders;
		TArray<FColoredDot3D> RestVisualDots;
		FBox CombinedVisualBounds = RestGrid.Bounds;

		for (const FColliderPrimitiveInstance& Prim : AllPrims)
		{
			if (Prim.BoundsCS.IsValid) CombinedVisualBounds += Prim.BoundsCS;

			// UE 5.9 FTaperedCapsule::PhiWithNormal guillotine truncation check (TaperedCapsule.h:111-119):
			// when 0 < Length < 1.15 * |Radius0 - Radius1|, clamping DistanceAlongAxis to [0, Length] truncates the
			// larger sphere past the smaller endcap into an abrupt shelf instead of evaluating a smooth RoundCone.
			if (Prim.Kind == EColliderShapeKind::TaperedCapsule &&
				Prim.CylinderLength > 1.0e-4f &&
				Prim.CylinderLength < 1.15f * FMath::Abs(Prim.Radius0 - Prim.Radius1))
			{
				++Report.GuillotineTruncatedTaperedCapsuleCount;
				const float ShortfallMm = (1.15f * FMath::Abs(Prim.Radius0 - Prim.Radius1) - Prim.CylinderLength) * 10.0f;
				FPhysicsAssetColliderOffender Off;
				Off.BoneName = Prim.BoneName.ToString();
				Off.PrimitiveType = Prim.PrimitiveTypeName;
				Off.PrimitiveIndex = Prim.PrimitiveIndex;
				Off.SourceAssetName = Prim.SourceAssetName;
				Off.IssueType = TEXT("GUILLOTINE_TAPERED_CAPSULE");
				Off.SeverityMm = FMath::Max(ShortfallMm, 1.0f);
				Off.LocationCm = (Prim.Radius0 >= Prim.Radius1) ? Prim.P1CS : Prim.P0CS;
				Off.Detail = FString::Printf(
					TEXT("TaperedCapsule[%d] on %s (%s) has Length=%.2f cm < 1.15*|R0-R1|=%.2f cm (R0=%.2f, R1=%.2f); UE 5.9 FTaperedCapsule::PhiWithNormal guillotines the larger endcap into a flat shelf."),
					Prim.PrimitiveIndex, *Off.BoneName, *Prim.SourceAssetName,
					Prim.CylinderLength, 1.15f * FMath::Abs(Prim.Radius0 - Prim.Radius1), Prim.Radius0, Prim.Radius1);
				Offenders.Add(MoveTemp(Off));
			}

			float PrimWorstProtrusionMm = -FLT_MAX;
			FVector PrimWorstPos = Prim.CenterCS;
			bool bEvaluatedAnySample = false;
			float PrimWorstApertureExposedMm = 0.0f;
			FVector PrimWorstAperturePos = Prim.CenterCS;

			for (const FVector& SPos : Prim.SurfaceSamplesCS)
			{
				float SignedCm = 0.0f;
				float UnsignedCm = 0.0f;
				bool bNearOpenCap = false;
				if (!QuerySignedDistanceToSurface(RestGrid, SPos, VisitStamp, CurStamp, SignedCm, UnsignedCm, bNearOpenCap))
				{
					continue;
				}
				if (bNearOpenCap)
				{
					continue;
				}
				bEvaluatedAnySample = true;
				float ProtrusionMm = SignedCm * 10.0f;
				bool bSampleExposedAboveAperture = false;
				// Check aperture exposure independently of MaxAllowedProtrusionMm whenever a collider sample sits
				// genuinely proud (> 2.5 mm) of recessed sternum skin inside the cleavage valley (never false-firing
				// on flush/recessed ribcage colliders <= 2.5 mm, yet catching modest 3..7 mm bridges even when
				// MaxAllowedProtrusionMm is relaxed).
				const float BridgeApertureCheckFloorMm = FMath::Min(SafeMaxProtrusionMm * 0.5f, 2.5f);
				if (ProtrusionMm > BridgeApertureCheckFloorMm)
				{
					bool bExposedAboveAperture = false;
					float ExposedMm = 0.0f;
					const bool bExemptBridge = EvaluateConcavityBridgeSample(Prim.BoneName, SPos, true, ProtrusionMm, bExposedAboveAperture, ExposedMm);
					if (bExposedAboveAperture)
					{
						bSampleExposedAboveAperture = true;
						if (ExposedMm > PrimWorstApertureExposedMm)
						{
							PrimWorstApertureExposedMm = ExposedMm;
							PrimWorstAperturePos = SPos;
						}
					}
					if (bExemptBridge && ProtrusionMm > SafeMaxProtrusionMm * 0.5f)
					{
						++Report.ConcavityBridgeExemptSampleCount;
						RestVisualDots.Add({ SPos, FColor(65, 210, 185, 195), 1 }); // concavity-bridge teal
						continue;
					}
				}
				AllProtrusionSamplesMm.Add(FMath::Max(ProtrusionMm, 0.0f));
				if (ProtrusionMm > PrimWorstProtrusionMm)
				{
					PrimWorstProtrusionMm = ProtrusionMm;
					PrimWorstPos = SPos;
				}

				FColor DotCol = FColor(55, 220, 110, 180); // flush/recessed green
				int32 DotR = 1;
				if (ProtrusionMm > SafeMaxProtrusionMm || bSampleExposedAboveAperture)
				{
					DotCol = FColor(255, 45, 45, 245); // overshoot bulge or exposed sternum-bridge red
					DotR = 2;
				}
				else if (ProtrusionMm > SafeMaxProtrusionMm * 0.5f)
				{
					DotCol = FColor(250, 185, 40, 210); // caution amber
				}
				RestVisualDots.Add({ SPos, DotCol, DotR });
			}

			if (PrimWorstApertureExposedMm > 0.0f)
			{
				++Report.SternumBridgeExposedPrimitiveCount;
				Report.SternumBridgeExposedAboveApertureMm = FMath::Max(Report.SternumBridgeExposedAboveApertureMm, PrimWorstApertureExposedMm);
				FPhysicsAssetColliderOffender Off;
				Off.BoneName = Prim.BoneName.ToString();
				Off.PrimitiveType = Prim.PrimitiveTypeName;
				Off.PrimitiveIndex = Prim.PrimitiveIndex;
				Off.SourceAssetName = Prim.SourceAssetName;
				Off.IssueType = TEXT("STERNUM_BRIDGE_ABOVE_APERTURE");
				Off.SeverityMm = PrimWorstApertureExposedMm;
				Off.LocationCm = PrimWorstAperturePos;
				Off.Detail = FString::Printf(
					TEXT("%s[%d] on %s (%s) sternum concavity bridge protrudes %.1f mm above garment anterior neckline aperture Z=%.1f cm (limit %.1f mm; props open low-cut collar off chest)."),
					*Prim.PrimitiveTypeName, Prim.PrimitiveIndex, *Off.BoneName, *Prim.SourceAssetName,
					PrimWorstApertureExposedMm, Report.DetectedAnteriorNecklineApertureZCm, Config.MaxAllowedSternumBridgeAboveApertureMm);
				Offenders.Add(MoveTemp(Off));
			}

			if (bEvaluatedAnySample && PrimWorstProtrusionMm > Report.WorstColliderSkinProtrusionMm)
			{
				Report.WorstColliderSkinProtrusionMm = PrimWorstProtrusionMm;
				Report.WorstOvershootBoneName = Prim.BoneName.ToString();
			}
			if (bEvaluatedAnySample && PrimWorstProtrusionMm > SafeMaxProtrusionMm)
			{
				++Report.OvershootPrimitiveCount;
				FPhysicsAssetColliderOffender Off;
				Off.BoneName = Prim.BoneName.ToString();
				Off.PrimitiveType = Prim.PrimitiveTypeName;
				Off.PrimitiveIndex = Prim.PrimitiveIndex;
				Off.SourceAssetName = Prim.SourceAssetName;
				Off.IssueType = TEXT("SKIN_OVERSHOOT");
				Off.SeverityMm = PrimWorstProtrusionMm;
				Off.WorstTimeSec = 0.0f;
				Off.LocationCm = PrimWorstPos;
				Off.Detail = FString::Printf(TEXT("%s[%d] on %s (%s) protrudes +%.1f mm past skin (limit %.1f mm)."),
					*Prim.PrimitiveTypeName, Prim.PrimitiveIndex, *Off.BoneName, *Prim.SourceAssetName, PrimWorstProtrusionMm, SafeMaxProtrusionMm);
				Offenders.Add(MoveTemp(Off));
			}
		}
		if (AllProtrusionSamplesMm.Num() > 0)
		{
			AllProtrusionSamplesMm.Sort();
			const int32 P95Idx = FMath::Clamp((AllProtrusionSamplesMm.Num() * 95) / 100, 0, AllProtrusionSamplesMm.Num() - 1);
			Report.P95ColliderSkinProtrusionMm = AllProtrusionSamplesMm[P95Idx];
		}

		// 4. Uncovered skin check on collider-covered bones (prevents cloth/ragdoll poke-through from undersized capsules)
		TSet<int32> CoveredBones;
		TBitArray<> IsSoftTissueBone(false, FMath::Max(NumBones, 1));
		for (int32 b = 0; b < NumBones; ++b)
		{
			const FString BLow = RefSkel.GetBoneName(b).ToString().ToLower();
			if (BLow.Contains(TEXT("breast")) || BLow.Contains(TEXT("pec")) || BLow.Contains(TEXT("glute")) ||
				BLow.Contains(TEXT("nipple")) || BLow.StartsWith(TEXT("pp_breast")) || BLow.Contains(TEXT("breastdyn")) ||
				BLow.Contains(TEXT("pp_glute")))
			{
				IsSoftTissueBone[b] = true;
			}
		}

		TSet<int32> SoftTissueDynamicCoveredBones;
		for (const FColliderPrimitiveInstance& Prim : AllPrims)
		{
			CoveredBones.Add(Prim.BoneIndex);
			if (IsSoftTissueBone.IsValidIndex(Prim.BoneIndex) && IsSoftTissueBone[Prim.BoneIndex])
			{
				SoftTissueDynamicCoveredBones.Add(Prim.BoneIndex);
			}
		}
		// Only credit soft-tissue child bones that ACTUALLY have a dedicated USkeletalBodySetup in PrimaryPA,
		// CompanionPA, or an active cloth collision source PhysicsAsset on the audited garment (e.g. dynamic
		// PP_BreastDyn_* slots whose static RestPose radius may be retracted/zero — NEVER blindly exempt bones
		// that have no body setup at all!).
		auto RegisterSoftTissueSetupsFromPA = [&](const UPhysicsAsset* InPA)
		{
			if (!IsValid(InPA)) return;
			for (const TObjectPtr<USkeletalBodySetup>& Setup : InPA->SkeletalBodySetups)
			{
				if (!IsValid(Setup)) continue;
				const int32 BIdx = RefSkel.FindBoneIndex(Setup->BoneName);
				if (BIdx != INDEX_NONE && IsSoftTissueBone.IsValidIndex(BIdx) && IsSoftTissueBone[BIdx])
				{
					SoftTissueDynamicCoveredBones.Add(BIdx);
				}
			}
		};
		RegisterSoftTissueSetupsFromPA(PrimaryPA);
		RegisterSoftTissueSetupsFromPA(CompanionPA);
		if (const USkeletalMeshComponent* GarmentSkelForSources = Cast<USkeletalMeshComponent>(OptionalGarmentMeshOrComponent))
		{
			for (const FClothCollisionSource& Src : GarmentSkelForSources->GetClothCollisionSources())
			{
				RegisterSoftTissueSetupsFromPA(Src.SourcePhysicsAsset.Get());
			}
		}

		// Credit parent torso/pelvis bones ONLY when:
		//  1) DomBone is NOT itself a soft-tissue bone (so uncovered skin on breast/pec/glute bones still fails!),
		//  2) DomBone is an ancestor torso/pelvis bone of the covered child soft-tissue bone (supporting digit suffixes
		//     such as Spine1 / spine01 / CC_Base_Spine01 while excluding unrelated limbs),
		//  3) the vertex carries >= 0.15 weight on that child soft-tissue bone, lies on the same horizontal & front/back
		//     hemisphere relative to the child's immediate spine/pelvis parent (projected perpendicular to CharUp so
		//     vertical pelvis->breast elevation NEVER lets posterior back vertices pass!), AND sits within the child's
		//     derived vertical soft-tissue band.
		auto IsTorsoOrPelvisAncestorOf = [&](int32 AncestorIdx, int32 ChildIdx) -> bool
		{
			if (AncestorIdx == INDEX_NONE || ChildIdx == INDEX_NONE || AncestorIdx == ChildIdx) return false;
			const TArray<FString> AncToks = TokenizeName(RefSkel.GetBoneName(AncestorIdx));
			if (!HasAnyStemToken(AncToks, { TEXT("spine"), TEXT("pelvis"), TEXT("hips"), TEXT("hip"), TEXT("chest"), TEXT("torso"), TEXT("rib"), TEXT("clavicle") }))
			{
				return false;
			}
			int32 Cur = RefSkel.GetParentIndex(ChildIdx);
			int32 Guard = 0;
			while (Cur != INDEX_NONE && Guard++ < 64)
			{
				if (Cur == AncestorIdx) return true;
				Cur = RefSkel.GetParentIndex(Cur);
			}
			return false;
		};
		const double DerivedCharHeightCm = (BodyMaxZ > BodyMinZ + 10.0) ? (BodyMaxZ - BodyMinZ) : FMath::Max(RestGrid.Bounds.GetSize().Z, 40.0);
		const double MinSoftTissueHorizCm = FMath::Clamp(DerivedCharHeightCm * 0.006, 0.15, 1.0);
		const double MinSoftTissueHorizSq = MinSoftTissueHorizCm * MinSoftTissueHorizCm;
		auto VertexCoveredByChildSoftTissueSlot = [&](int32 VertIdx, int32 DomBone, const FVector& VertPosCS) -> bool
		{
			if (SoftTissueDynamicCoveredBones.Num() == 0 || !Mesh.Influences.IsValidIndex(VertIdx)) return false;
			for (const FBoneWeightPair& BW : Mesh.Influences[VertIdx])
			{
				if (BW.Weight < 0.15f || !SoftTissueDynamicCoveredBones.Contains(BW.BoneIndex)) continue;
				if (!IsTorsoOrPelvisAncestorOf(DomBone, BW.BoneIndex)) continue;
				if (!RefCS.IsValidIndex(BW.BoneIndex)) continue;

				const FVector ChildPos = RefCS[BW.BoneIndex].GetLocation();
				// Walk up from BW.BoneIndex (stopping after DomBone) to pick the nearest non-soft-tissue axial
				// torso/pelvis ancestor with non-degenerate horizontal offset from ChildPos (handles co-located
				// helper bones AND nested soft-tissue chains like spine_04 -> pp_LeftBreast -> pp_NippleL).
				int32 RefAnchorIdx = DomBone;
				int32 Cur = RefSkel.GetParentIndex(BW.BoneIndex);
				int32 Guard = 0;
				while (Cur != INDEX_NONE && Guard++ < 64)
				{
					const bool bCurIsSoftTissue = IsSoftTissueBone.IsValidIndex(Cur) && IsSoftTissueBone[Cur];
					if (!bCurIsSoftTissue && RefCS.IsValidIndex(Cur))
					{
						const TArray<FString> CurToks = TokenizeName(RefSkel.GetBoneName(Cur));
						if (HasAnyStemToken(CurToks, { TEXT("spine"), TEXT("pelvis"), TEXT("hips"), TEXT("hip"), TEXT("chest"), TEXT("torso"), TEXT("rib"), TEXT("clavicle") }))
						{
							const FVector CandOff = ChildPos - RefCS[Cur].GetLocation();
							const FVector CandHoriz = CandOff - CharUp * FVector::DotProduct(CandOff, CharUp);
							if (CandHoriz.SizeSquared() > MinSoftTissueHorizSq)
							{
								RefAnchorIdx = Cur;
								break;
							}
						}
					}
					if (Cur == DomBone) break;
					Cur = RefSkel.GetParentIndex(Cur);
				}
				if (!RefCS.IsValidIndex(RefAnchorIdx)) continue;

				const FVector AnchorPos = RefCS[RefAnchorIdx].GetLocation();
				const FVector ChildOff = ChildPos - AnchorPos;
				const FVector VertOff = VertPosCS - AnchorPos;
				const FVector ChildHoriz = ChildOff - CharUp * FVector::DotProduct(ChildOff, CharUp);
				const FVector VertHoriz = VertOff - CharUp * FVector::DotProduct(VertOff, CharUp);
				// Fail closed if horizontal offset is degenerate (cannot separate anterior vs posterior hemisphere)
				if (ChildHoriz.SizeSquared() <= MinSoftTissueHorizSq)
				{
					continue;
				}
				if (FVector::DotProduct(VertHoriz, ChildHoriz) <= 0.0)
				{
					continue;
				}
				const double ChildFwd = FVector::DotProduct(ChildHoriz, CharFwd);
				if (FMath::Abs(ChildFwd) > MinSoftTissueHorizCm && (FVector::DotProduct(VertHoriz, CharFwd) * ChildFwd) <= 0.0)
				{
					continue;
				}
				const double MaxVertBandCm = FMath::Max(DerivedCharHeightCm * 0.14, ChildHoriz.Size() * 1.5);
				if (FMath::Abs(FVector::DotProduct(VertPosCS - ChildPos, CharUp)) > MaxVertBandCm)
				{
					continue;
				}
				return true;
			}
			return false;
		};
		const double GarmentReachMarginCm = FMath::Max(2.5, static_cast<double>(EffectiveGarmentThicknessCm) * 3.0);
		FVector WorstUncoveredPos = FVector::ZeroVector;
		for (int32 v = 0; v < Mesh.RestPositions.Num(); ++v)
		{
			if (!Mesh.ValidVertexMask[v] || Mesh.Influences[v].Num() == 0) continue;
			const int32 DomBone = Mesh.Influences[v][0].BoneIndex;
			if (!CoveredBones.Contains(DomBone)) continue;
			const FVector3f& Pf = Mesh.RestPositions[v];
			if (Pf.ContainsNaN() || Pf.GetAbsMax() >= 1.0e5f) continue;
			const FVector P(Pf);
			const bool bDomIsSoftTissue = IsSoftTissueBone.IsValidIndex(DomBone) && IsSoftTissueBone[DomBone];
			if (!bDomIsSoftTissue && VertexCoveredByChildSoftTissueSlot(v, DomBone, P))
			{
				continue;
			}

			if (bHasGarmentScope)
			{
				const double VZ = FVector::DotProduct(P, CharUp);
				if (VZ < GarmentMinZ - GarmentReachMarginCm || VZ > GarmentMaxZ + GarmentReachMarginCm)
				{
					++Report.OutOfGarmentExcludedSkinVertexCount;
					continue;
				}
				const TArray<FString> DomToks = TokenizeName(RefSkel.GetBoneName(DomBone));
				const bool bIsFootOrToe = HasAnyToken(DomToks, { TEXT("foot"), TEXT("ankle"), TEXT("ball"), TEXT("toe") });
				const bool bIsHandOrHead = HasAnyToken(DomToks, { TEXT("hand"), TEXT("wrist"), TEXT("thumb"), TEXT("index"), TEXT("middle"), TEXT("ring"), TEXT("pinky"), TEXT("finger"), TEXT("head"), TEXT("neck"), TEXT("jaw"), TEXT("face") });
				if (bIsFootOrToe)
				{
					// Exclude downward-facing plantar sole vertices and bare forefoot/toes beyond ankle-length garment reach
					// (adding a 25 cm forefoot bar causes the walking hem-scoop forklift trap!)
					if (Mesh.RestVertexNormals.IsValidIndex(v) &&
						FVector::DotProduct(FVector(Mesh.RestVertexNormals[v]), CharUp) < -0.45)
					{
						++Report.OutOfGarmentExcludedSkinVertexCount;
						continue;
					}
					float GSigned = 0.0f, GUnsigned = 0.0f;
					bool bGCap = false;
					if (QuerySignedDistanceToSurface(GarmentGrid, P, GarmentVisitStamp, GarmentCurStamp, GSigned, GUnsigned, bGCap) &&
						GUnsigned > 3.2f)
					{
						++Report.OutOfGarmentExcludedSkinVertexCount;
						continue;
					}
				}
				else if (bIsHandOrHead)
				{
					float GSigned = 0.0f, GUnsigned = 0.0f;
					bool bGCap = false;
					if (QuerySignedDistanceToSurface(GarmentGrid, P, GarmentVisitStamp, GarmentCurStamp, GSigned, GUnsigned, bGCap) &&
						GUnsigned > 4.0f)
					{
						++Report.OutOfGarmentExcludedSkinVertexCount;
						continue;
					}
				}
			}

			float MinOutsideCm = FLT_MAX;
			for (const FColliderPrimitiveInstance& Prim : AllPrims)
			{
				// Fast AABB lower bound
				if (Prim.BoundsCS.IsValid)
				{
					const double BoxD2 = Prim.BoundsCS.ComputeSquaredDistanceToPoint(P);
					if (BoxD2 >= static_cast<double>(MinOutsideCm) * static_cast<double>(MinOutsideCm))
					{
						continue;
					}
				}
				const float D = DistanceOutsidePrimitiveCm(Prim, P);
				if (D < MinOutsideCm)
				{
					MinOutsideCm = D;
					if (MinOutsideCm <= 1.0e-4f) break;
				}
			}
			const float OutsideMm = (MinOutsideCm < FLT_MAX * 0.5f) ? (MinOutsideCm * 10.0f) : 0.0f;
			if (OutsideMm > Report.WorstUncoveredSkinMm)
			{
				Report.WorstUncoveredSkinMm = OutsideMm;
				Report.WorstUncoveredBoneName = RefSkel.GetBoneName(DomBone).ToString();
				WorstUncoveredPos = P;
			}
			if (OutsideMm > SafeMaxUncoveredMm)
			{
				++Report.UncoveredSkinVertexCount;
				if ((Report.UncoveredSkinVertexCount % 3) == 1)
				{
					RestVisualDots.Add({ P, FColor(40, 215, 255, 225), 2 }); // cyan uncovered skin
				}
			}
		}
		if (Report.UncoveredSkinVertexCount > 0)
		{
			FPhysicsAssetColliderOffender Off;
			Off.BoneName = Report.WorstUncoveredBoneName;
			Off.PrimitiveType = TEXT("Skin");
			Off.PrimitiveIndex = 0;
			Off.SourceAssetName = PrimaryPA->GetName();
			Off.IssueType = TEXT("UNCOVERED_SKIN");
			Off.SeverityMm = Report.WorstUncoveredSkinMm;
			Off.LocationCm = WorstUncoveredPos;
			Off.Detail = FString::Printf(TEXT("%d skin verts on covered bone(s) extend outside colliders (worst %.1f mm on %s, limit %.1f mm)."),
				Report.UncoveredSkinVertexCount, Report.WorstUncoveredSkinMm, *Report.WorstUncoveredBoneName, SafeMaxUncoveredMm);
			Offenders.Add(MoveTemp(Off));
		}

		// 5. Duplicate / stacked overlapping collider check (within Primary PA AND across Primary + Companion PA)
		for (int32 i = 0; i < AllPrims.Num(); ++i)
		{
			const FColliderPrimitiveInstance& A = AllPrims[i];
			if (A.SurfaceSamplesCS.Num() == 0) continue;
			for (int32 j = i + 1; j < AllPrims.Num(); ++j)
			{
				const FColliderPrimitiveInstance& B = AllPrims[j];
				if (B.SurfaceSamplesCS.Num() == 0) continue;
				// Fast AABB rejection
				if (A.BoundsCS.IsValid && B.BoundsCS.IsValid && !A.BoundsCS.Intersect(B.BoundsCS))
				{
					continue;
				}
				// Compare primitives sharing a bone OR across Primary+Companion PA
				const bool bSameBone = (A.BoneIndex == B.BoneIndex);
				const bool bCrossAsset = (A.bIsCompanion != B.bIsCompanion);
				if (!bSameBone && !bCrossAsset) continue;

				const float TolCm = 0.25f; // 2.5 mm surface tolerance
				int32 AInB = 0;
				for (const FVector& Pt : A.SurfaceSamplesCS)
				{
					if (DistanceOutsidePrimitiveCm(B, Pt) <= TolCm) ++AInB;
				}
				const float FracAInB = static_cast<float>(AInB) / static_cast<float>(A.SurfaceSamplesCS.Num());
				if (FracAInB < 0.80f) continue;

				int32 BInA = 0;
				for (const FVector& Pt : B.SurfaceSamplesCS)
				{
					if (DistanceOutsidePrimitiveCm(A, Pt) <= TolCm) ++BInA;
				}
				const float FracBInA = static_cast<float>(BInA) / static_cast<float>(B.SurfaceSamplesCS.Num());
				if (FracBInA >= 0.80f)
				{
					++Report.DuplicateColliderPairCount;
					FPhysicsAssetColliderOffender Off;
					Off.BoneName = A.BoneName.ToString();
					Off.PrimitiveType = A.PrimitiveTypeName;
					Off.PrimitiveIndex = A.PrimitiveIndex;
					Off.SourceAssetName = bCrossAsset ? FString::Printf(TEXT("%s+%s"), *A.SourceAssetName, *B.SourceAssetName) : A.SourceAssetName;
					Off.IssueType = TEXT("DUPLICATE_OVERLAP");
					Off.SeverityMm = FMath::Max(A.Radius0, B.Radius0) * 10.0f;
					Off.LocationCm = 0.5 * (A.CenterCS + B.CenterCS);
					Off.Detail = FString::Printf(TEXT("Stacked duplicate overlap (%.0f%%/%.0f%%) between %s:%s[%d] and %s:%s[%d] on %s."),
						FracAInB * 100.0f, FracBInA * 100.0f,
						*A.SourceAssetName, *A.PrimitiveTypeName, A.PrimitiveIndex,
						*B.SourceAssetName, *B.PrimitiveTypeName, B.PrimitiveIndex,
						*A.BoneName.ToString());
					Offenders.Add(MoveTemp(Off));
				}
			}
		}

		// 6. Skin-referenced longitudinal step cliff check on multi-primitive bones (catches stepped _Ant shin capsules & sub-gluteal shelves!)
		TMap<int32, TArray<int32>> BoneToPrimIndices;
		for (int32 i = 0; i < AllPrims.Num(); ++i)
		{
			BoneToPrimIndices.FindOrAdd(AllPrims[i].BoneIndex).Add(i);
		}
		TMap<int32, TArray<FVector>> BoneSkinVerts;
		for (int32 v = 0; v < Mesh.RestPositions.Num(); ++v)
		{
			if (!Mesh.ValidVertexMask[v] || Mesh.Influences[v].Num() == 0) continue;
			const int32 DomBone = Mesh.Influences[v][0].BoneIndex;
			if (!BoneToPrimIndices.Contains(DomBone)) continue;
			const FVector3f& Pf = Mesh.RestPositions[v];
			if (!Pf.ContainsNaN() && Pf.GetAbsMax() < 1.0e5f)
			{
				BoneSkinVerts.FindOrAdd(DomBone).Add(FVector(Pf));
			}
		}

		for (const auto& BKV : BoneToPrimIndices)
		{
			const int32 BoneIdx = BKV.Key;
			const TArray<int32>& PIdxs = BKV.Value;
			if (PIdxs.Num() < 2) continue;
			const TArray<FVector>* SkinVs = BoneSkinVerts.Find(BoneIdx);
			if (!SkinVs || SkinVs->Num() < 12) continue;

			// Determine primary bone axis from longest primitive or child bone direction (fallback CharUp)
			FVector BoneOrigin = RefCS[BoneIdx].GetLocation();
			FVector BoneAxis = CharUp;
			float LongestPrim = 0.0f;
			for (int32 pi : PIdxs)
			{
				if (AllPrims[pi].CylinderLength > LongestPrim)
				{
					LongestPrim = AllPrims[pi].CylinderLength;
					BoneAxis = AllPrims[pi].AxisCS;
				}
			}
			if (LongestPrim < 2.0f)
			{
				for (int32 c = BoneIdx + 1; c < NumBones; ++c)
				{
					if (RefSkel.GetParentIndex(c) == BoneIdx && !IsHelperBoneName(RefSkel.GetBoneName(c)))
					{
						const FVector D = RefCS[c].GetLocation() - BoneOrigin;
						if (D.SizeSquared() > 4.0) { BoneAxis = D.GetSafeNormal(); break; }
					}
				}
			}
			const FVector RefPerp = (FMath::Abs(FVector::DotProduct(BoneAxis, CharFwd)) < 0.9) ? CharFwd : CharLeft;
			const FVector QuadU = FVector::CrossProduct(RefPerp, BoneAxis).GetSafeNormal();
			const FVector QuadV = FVector::CrossProduct(BoneAxis, QuadU).GetSafeNormal();
			const FVector QuadDirs[4] = { QuadU, -QuadU, QuadV, -QuadV };

			// Axial range across skin verts on this bone
			double MinT = DBL_MAX, MaxT = -DBL_MAX;
			for (const FVector& SV : *SkinVs)
			{
				const double T = FVector::DotProduct(SV - BoneOrigin, BoneAxis);
				MinT = FMath::Min(MinT, T);
				MaxT = FMath::Max(MaxT, T);
			}
			const double Span = MaxT - MinT;
			if (Span < 5.0) continue;
			const int32 NumBins = FMath::Clamp(FMath::RoundToInt(Span / 3.0), 4, 20);
			const double BinSize = Span / static_cast<double>(NumBins);

			// Build local parent/self/child bone set (plus twist/helper descendants) so oblique hip/knee/shoulder weight
			// seams stay seamlessly covered while opposite-limb (thigh_l vs thigh_r) and hanging-arm vertices are excluded.
			TSet<int32> LocalChainBones;
			LocalChainBones.Add(BoneIdx);
			const int32 ParentBone = RefSkel.GetParentIndex(BoneIdx);
			if (ParentBone != INDEX_NONE)
			{
				LocalChainBones.Add(ParentBone);
			}
			for (int32 c = BoneIdx + 1; c < NumBones; ++c)
			{
				const int32 CP = RefSkel.GetParentIndex(c);
				if (CP == BoneIdx || (LocalChainBones.Contains(CP) && CP != ParentBone && IsHelperBoneName(RefSkel.GetBoneName(c))))
				{
					LocalChainBones.Add(c);
				}
			}

			double MaxLocalRad = 4.0;
			for (int32 pi : PIdxs)
			{
				for (const FVector& SP : AllPrims[pi].SurfaceSamplesCS)
				{
					const FVector Rel = SP - BoneOrigin;
					const double T = FVector::DotProduct(Rel, BoneAxis);
					const double Rad = (Rel - BoneAxis * T).Size();
					MaxLocalRad = FMath::Max(MaxLocalRad, Rad);
				}
			}
			const double SkinNeighborhoodRadSq = FMath::Square(MaxLocalRad + 6.0);

			struct FLocalSkinSample
			{
				FVector Rel;
				int32 Bin;
			};
			TArray<FLocalSkinSample> LocalSkinSamples;
			for (int32 v = 0; v < Mesh.RestPositions.Num(); ++v)
			{
				if (!Mesh.ValidVertexMask[v] || Mesh.Influences[v].Num() == 0) continue;
				bool bInLocalChain = false;
				for (const FBoneWeightPair& BW : Mesh.Influences[v])
				{
					if (BW.Weight >= 0.05f && LocalChainBones.Contains(BW.BoneIndex))
					{
						bInLocalChain = true;
						break;
					}
				}
				if (!bInLocalChain) continue;
				const FVector3f& Pf = Mesh.RestPositions[v];
				if (Pf.ContainsNaN() || Pf.GetAbsMax() >= 1.0e5f) continue;
				const FVector Rel = FVector(Pf) - BoneOrigin;
				const double T = FVector::DotProduct(Rel, BoneAxis);
				if (T < MinT - BinSize * 0.5 || T > MaxT + BinSize * 0.5) continue;
				if ((Rel - BoneAxis * T).SizeSquared() > SkinNeighborhoodRadSq) continue;
				const int32 Bin = FMath::Clamp(FMath::FloorToInt((T - MinT) / BinSize), 0, NumBins - 1);
				LocalSkinSamples.Add({ Rel, Bin });
			}

			float BoneWorstStepMm = 0.0f;
			FVector BoneWorstStepPos = BoneOrigin;
			for (int32 q = 0; q < 4; ++q)
			{
				TArray<double> SkinMaxQ;
				TArray<double> CollMaxQ;
				TArray<bool> HasSkinBin;
				TArray<bool> HasCollBin;
				SkinMaxQ.Init(-DBL_MAX, NumBins);
				CollMaxQ.Init(-DBL_MAX, NumBins);
				HasSkinBin.Init(false, NumBins);
				HasCollBin.Init(false, NumBins);

				for (const FLocalSkinSample& S : LocalSkinSamples)
				{
					const double Proj = FVector::DotProduct(S.Rel, QuadDirs[q]);
					if (Proj <= 0.0) continue;
					if (Proj > SkinMaxQ[S.Bin]) { SkinMaxQ[S.Bin] = Proj; HasSkinBin[S.Bin] = true; }
				}
				// Interpolate empty interior skin bins (prevents coarser-ring limb meshes from dropping step checks!)
				for (int32 b = 0; b < NumBins; ++b)
				{
					if (HasSkinBin[b]) continue;
					int32 PrevB = b - 1;
					while (PrevB >= 0 && !HasSkinBin[PrevB]) --PrevB;
					int32 NextB = b + 1;
					while (NextB < NumBins && !HasSkinBin[NextB]) ++NextB;
					if (PrevB >= 0 && NextB < NumBins)
					{
						const double Alpha = static_cast<double>(b - PrevB) / static_cast<double>(NextB - PrevB);
						SkinMaxQ[b] = FMath::Lerp(SkinMaxQ[PrevB], SkinMaxQ[NextB], Alpha);
						HasSkinBin[b] = true;
					}
				}
				int32 FirstCollBin = NumBins;
				int32 LastCollBin = -1;
				// Accumulate collider envelope across ALL primitives in LocalChainBones (matching LocalSkinSamples which
				// already samples LocalChainBones!) so smooth cross-joint capsule handoffs (e.g. pelvis apron <-> thigh AntRamp
				// or thigh <-> calf) never false-fire a step cliff where the neighboring chain bone seamlessly covers the bin!
				for (int32 ChainPrimIdx = 0; ChainPrimIdx < AllPrims.Num(); ++ChainPrimIdx)
				{
					const FColliderPrimitiveInstance& CPrim = AllPrims[ChainPrimIdx];
					if (!LocalChainBones.Contains(CPrim.BoneIndex)) continue;
					for (const FVector& SP : CPrim.SurfaceSamplesCS)
					{
						if (IsAxialConcavityBridgeSample(CPrim.BoneName, SP)) continue;
						const FVector RelSP = SP - BoneOrigin;
						const double T = FVector::DotProduct(RelSP, BoneAxis);
						if (T < MinT - BinSize * 0.5 || T > MaxT + BinSize * 0.5) continue;
						if ((RelSP - BoneAxis * T).SizeSquared() > SkinNeighborhoodRadSq) continue;
						const double Proj = FVector::DotProduct(RelSP, QuadDirs[q]);
						if (Proj <= 0.0) continue;
						const int32 Bin = FMath::Clamp(FMath::FloorToInt((T - MinT) / BinSize), 0, NumBins - 1);
						if (Proj > CollMaxQ[Bin]) { CollMaxQ[Bin] = Proj; HasCollBin[Bin] = true; }
						if (CPrim.BoneIndex == BoneIdx)
						{
							FirstCollBin = FMath::Min(FirstCollBin, Bin);
							LastCollBin = FMath::Max(LastCollBin, Bin);
						}
					}
				}
				// Exclude the outermost 1 end-cap bin on each side of the collider union when enough interior bins exist
				// so natural rounded capsule end-hemispheres terminating at a joint don't false-fire as step cliffs.
				const int32 InteriorStart = (LastCollBin - FirstCollBin >= 4) ? (FirstCollBin + 1) : FirstCollBin;
				const int32 InteriorEnd = (LastCollBin - FirstCollBin >= 4) ? (LastCollBin - 1) : LastCollBin;
				// Compare across a local longitudinal window (1..3 bins, ~3..9 cm) so both abrupt box jumps and
				// stacked capsule hemisphere drop-offs (e.g. posterior sub-gluteal shelves / stepped _Ant shins) register cleanly.
				for (int32 b = InteriorStart; b <= InteriorEnd; ++b)
				{
					if (!HasSkinBin[b] || !HasCollBin[b]) continue;
					const double Excess0 = CollMaxQ[b] - SkinMaxQ[b];
					const int32 MaxB2 = FMath::Min(InteriorEnd, b + 3);
					for (int32 b2 = b + 1; b2 <= MaxB2; ++b2)
					{
						if (!HasSkinBin[b2] || !HasCollBin[b2]) continue;
						const double Excess1 = CollMaxQ[b2] - SkinMaxQ[b2];
						// Only flag steps where at least one side genuinely protrudes outside skin (ignoring interior recesses)
						if (FMath::Max(Excess0, Excess1) <= 0.3) continue;
						const float StepMm = static_cast<float>(FMath::Abs(Excess1 - Excess0) * 10.0);
						if (StepMm > BoneWorstStepMm)
						{
							BoneWorstStepMm = StepMm;
							const double MidT = MinT + 0.5 * (static_cast<double>(b) + static_cast<double>(b2) + 1.0) * BinSize;
							BoneWorstStepPos = BoneOrigin + BoneAxis * MidT + QuadDirs[q] * FMath::Max(CollMaxQ[b], CollMaxQ[b2]);
						}
					}
				}
			}

			if (BoneWorstStepMm > Report.WorstLongitudinalStepCliffMm)
			{
				Report.WorstLongitudinalStepCliffMm = BoneWorstStepMm;
				Report.WorstStepCliffBoneName = RefSkel.GetBoneName(BoneIdx).ToString();
			}
			if (BoneWorstStepMm > SafeMaxStepCliffMm)
			{
				++Report.StepCliffCount;
				FPhysicsAssetColliderOffender Off;
				Off.BoneName = RefSkel.GetBoneName(BoneIdx).ToString();
				Off.PrimitiveType = TEXT("MultiPrim");
				Off.PrimitiveIndex = 0;
				Off.SourceAssetName = PrimaryPA->GetName();
				Off.IssueType = TEXT("STEP_CLIFF");
				Off.SeverityMm = BoneWorstStepMm;
				Off.LocationCm = BoneWorstStepPos;
				Off.Detail = FString::Printf(TEXT("Abrupt %.1f mm longitudinal collider-over-skin step cliff across %d primitives on %s (limit %.1f mm)."),
					BoneWorstStepMm, PIdxs.Num(), *Off.BoneName, SafeMaxStepCliffMm);
				Offenders.Add(MoveTemp(Off));
			}
		}

		// 6b. Optional Frame-0 Garment-vs-Collider traps (center-outside-garment 180-deg normal flip,
		//     < 2*CollisionThickness cross-bone valley pinch, and distal arm/hand capsules trapped inside closed skirt/cape cones).
		if (bHasGarmentScope && GarmentPos.Num() >= 3 && GarmentIdx.Num() >= 3)
		{
			{
				const float EffectiveThicknessCm = EffectiveGarmentThicknessCm;

				// Determine character midline origin in Component Space from pelvis/root or body bounds center
				FVector MidlineOriginCS = RestGrid.Bounds.IsValid ? RestGrid.Bounds.GetCenter() : FVector::ZeroVector;
				for (int32 b = 0; b < NumBones; ++b)
				{
					const TArray<FString> BToks = TokenizeName(RefSkel.GetBoneName(b));
					if (HasAnyToken(BToks, { TEXT("pelvis"), TEXT("hips"), TEXT("spine") }))
					{
						MidlineOriginCS = RefCS[b].GetLocation();
						break;
					}
				}

				// Precompute garment lateral span per vertical Z-slice (4 cm bins) so we can tell a torso/skirt/cape bell
				// spanning across the body midline from a narrow long-sleeve tube around an arm.
				const double TrapGarmentMinZ = GarmentGrid.Bounds.IsValid ? FVector::DotProduct(GarmentGrid.Bounds.GetCenter() - MidlineOriginCS, CharUp) - GarmentGrid.Bounds.GetExtent().Size() : -200.0;
				(void)TrapGarmentMinZ;

				// (A) COLLIDER_CENTER_OUTSIDE_REST_GARMENT_NORMAL_FLIP & (C) COLLIDER_TRAPPED_INSIDE_GARMENT_AT_FRAME0
				for (const FColliderPrimitiveInstance& Prim : AllPrims)
				{
					const TArray<FString> BToks = TokenizeName(Prim.BoneName);
					const bool bIsDistalArmOrHand = HasAnyToken(BToks, {
						TEXT("lowerarm"), TEXT("forearm"), TEXT("hand"), TEXT("wrist"),
						TEXT("thumb"), TEXT("index"), TEXT("middle"), TEXT("ring"), TEXT("pinky") });
					const bool bIsUncoveredHeadOrFoot = HasAnyToken(BToks, {
						TEXT("head"), TEXT("jaw"), TEXT("eye"), TEXT("facial"), TEXT("foot"), TEXT("ball"), TEXT("toe") });

					// Test axis sample points along the primitive spine
					TArray<TPair<FVector, float>, TInlineAllocator<3>> AxisProbes;
					AxisProbes.Emplace(Prim.CenterCS, 0.5f * (Prim.Radius0 + Prim.Radius1));
					if ((Prim.Kind == EColliderShapeKind::Sphyl || Prim.Kind == EColliderShapeKind::TaperedCapsule) && Prim.CylinderLength > 1.0f)
					{
						AxisProbes.Emplace(FMath::Lerp(Prim.P1CS, Prim.P0CS, 0.25), FMath::Lerp(Prim.Radius1, Prim.Radius0, 0.25f));
						AxisProbes.Emplace(FMath::Lerp(Prim.P1CS, Prim.P0CS, 0.75), FMath::Lerp(Prim.Radius1, Prim.Radius0, 0.75f));
					}

					if (!bIsUncoveredHeadOrFoot && !bIsDistalArmOrHand)
					{
						for (const TPair<FVector, float>& Probe : AxisProbes)
						{
							const FVector& AxisPt = Probe.Key;
							const float LocalPrimRadCm = FMath::Max(Probe.Value, 0.2f);
							float GarmentSignedCm = 0.0f;
							float GarmentUnsignedCm = 0.0f;
							bool bNearGarmentOpenCap = false;
							if (!QuerySignedDistanceToSurface(GarmentGrid, AxisPt, GarmentVisitStamp, GarmentCurStamp, GarmentSignedCm, GarmentUnsignedCm, bNearGarmentOpenCap))
							{
								continue;
							}
							if (bNearGarmentOpenCap)
							{
								continue;
							}
							// Only triggers when the rest garment is genuinely inside this collider's Chaos Cloth push sphere
							// (UnsignedDist < PrimRadius + Thickness) AND the collider's axis/center sits OUTSIDE the garment shell!
							const float PushReachCm = LocalPrimRadCm + EffectiveThicknessCm;
							if (GarmentSignedCm > 0.10f && GarmentUnsignedCm < PushReachCm - 0.05f)
							{
								// Cross-verify against body skin SDF so double-wall inner-lining normals never false-fire:
								// AxisPt must sit farther outside body skin than the garment wall between them!
								float AxisBodySignedCm = 0.0f, AxisBodyUnsignedCm = 0.0f;
								bool bAxisBodyCap = false;
								if (QuerySignedDistanceToSurface(RestGrid, AxisPt, VisitStamp, CurStamp, AxisBodySignedCm, AxisBodyUnsignedCm, bAxisBodyCap) &&
									AxisBodySignedCm > GarmentUnsignedCm * 0.25f)
								{
									++Report.CenterOutsideGarmentPrimitiveCount;
									RestVisualDots.Add({ AxisPt, FColor(255, 25, 25, 255), 3 });
									FPhysicsAssetColliderOffender Off;
									Off.BoneName = Prim.BoneName.ToString();
									Off.PrimitiveType = Prim.PrimitiveTypeName;
									Off.PrimitiveIndex = Prim.PrimitiveIndex;
									Off.SourceAssetName = Prim.SourceAssetName;
									Off.IssueType = TEXT("CENTER_OUTSIDE_GARMENT");
									Off.SeverityMm = GarmentSignedCm * 10.0f;
									Off.LocationCm = AxisPt;
									Off.Detail = FString::Printf(
										TEXT("%s[%d] on %s (%s) has its center/axis +%.1f mm OUTSIDE rest garment %s while garment sits inside push radius %.1f mm -> 180-deg inward Chaos Cloth normal flip!"),
										*Prim.PrimitiveTypeName, Prim.PrimitiveIndex, *Off.BoneName, *Prim.SourceAssetName,
										GarmentSignedCm * 10.0f, *Report.GarmentTargetName, PushReachCm * 10.0f);
									Offenders.Add(MoveTemp(Off));
									break;
								}
							}
						}
					}

					if (bIsDistalArmOrHand)
					{
						float GarmentSignedCm = 0.0f;
						float GarmentUnsignedCm = 0.0f;
						bool bNearGarmentOpenCap = false;
						if (QuerySignedDistanceToSurface(GarmentGrid, Prim.CenterCS, GarmentVisitStamp, GarmentCurStamp, GarmentSignedCm, GarmentUnsignedCm, bNearGarmentOpenCap) &&
							!bNearGarmentOpenCap && GarmentSignedCm < -0.50f)
						{
							// Check if garment at this height [Z - 4 .. Z + 4 cm] spans across the torso midline (torso/skirt/cape bell)
							// AND has zero separating sleeve wall between Prim.CenterCS and the torso midline!
							const double PrimZ = FVector::DotProduct(Prim.CenterCS - MidlineOriginCS, CharUp);
							double BandMinX = DBL_MAX, BandMaxX = -DBL_MAX;
							int32 BandVerts = 0;
							for (const FVector3f& GVf : GarmentPos)
							{
								if (GVf.ContainsNaN()) continue;
								const FVector Rel = FVector(GVf) - MidlineOriginCS;
								if (FMath::Abs(FVector::DotProduct(Rel, CharUp) - PrimZ) <= 4.5)
								{
									const double X = FVector::DotProduct(Rel, CharLeft);
									BandMinX = FMath::Min(BandMinX, X);
									BandMaxX = FMath::Max(BandMaxX, X);
									++BandVerts;
								}
							}
							const bool bSpansTorsoMidline = (BandVerts >= 6 && BandMinX < -4.0 && BandMaxX > 4.0 && (BandMaxX - BandMinX) > 22.0);
							if (bSpansTorsoMidline)
							{
								const FVector RelCenter = Prim.CenterCS - MidlineOriginCS;
								const FVector MidlineAtSameYZ = Prim.CenterCS - CharLeft * FVector::DotProduct(RelCenter, CharLeft);
								if (!SegmentHitsAnyTriangleInGrid(GarmentGrid, Prim.CenterCS, MidlineAtSameYZ))
								{
									++Report.TrappedInsideGarmentPrimitiveCount;
									RestVisualDots.Add({ Prim.CenterCS, FColor(255, 95, 20, 255), 3 });
									FPhysicsAssetColliderOffender Off;
									Off.BoneName = Prim.BoneName.ToString();
									Off.PrimitiveType = Prim.PrimitiveTypeName;
									Off.PrimitiveIndex = Prim.PrimitiveIndex;
									Off.SourceAssetName = Prim.SourceAssetName;
									Off.IssueType = TEXT("TRAPPED_INSIDE_GARMENT");
									Off.SeverityMm = FMath::Abs(GarmentSignedCm) * 10.0f;
									Off.LocationCm = Prim.CenterCS;
									Off.Detail = FString::Printf(
										TEXT("Distal limb collider %s[%d] on %s is trapped %.1f mm inside closed torso/skirt garment cone %s at Frame 0 (no sleeve wall separating limb from torso)."),
										*Prim.PrimitiveTypeName, Prim.PrimitiveIndex, *Off.BoneName,
										FMath::Abs(GarmentSignedCm) * 10.0f, *Report.GarmentTargetName);
									Offenders.Add(MoveTemp(Off));
								}
							}
						}
					}
				}

				// (B) COLLIDER_CROSS_BONE_PINCH_TRAP: opposing cross-bone collider shells overlapping on rest garment vertices
				const int32 MinPinchVertCount = (GarmentPos.Num() < 64) ? 1 : 2;
				for (int32 i = 0; i < AllPrims.Num(); ++i)
				{
					const FColliderPrimitiveInstance& A = AllPrims[i];
					if (!A.BoundsCS.IsValid) continue;
					const FBox ExpA = A.BoundsCS.ExpandBy(static_cast<double>(EffectiveThicknessCm * 1.25f));
					for (int32 j = i + 1; j < AllPrims.Num(); ++j)
					{
						const FColliderPrimitiveInstance& B = AllPrims[j];
						if (A.BoneIndex == B.BoneIndex || !B.BoundsCS.IsValid) continue;
						const FBox ExpB = B.BoundsCS.ExpandBy(static_cast<double>(EffectiveThicknessCm * 1.25f));
						if (!ExpA.Intersect(ExpB)) continue;

						const FBox OverlapBox(ExpA.Min.ComponentMax(ExpB.Min), ExpA.Max.ComponentMin(ExpB.Max));
						int32 PinchedVerts = 0;
						float TightestValleyGapMm = FLT_MAX;
						FVector WorstPinchPt = 0.5 * (A.CenterCS + B.CenterCS);

						for (const FVector3f& GVf : GarmentPos)
						{
							if (GVf.ContainsNaN()) continue;
							const FVector GV(GVf);
							if (!OverlapBox.IsInsideOrOn(GV)) continue;
							const float DistA = DistanceOutsidePrimitiveCm(A, GV);
							if (DistA >= EffectiveThicknessCm) continue;
							const float DistB = DistanceOutsidePrimitiveCm(B, GV);
							if (DistB >= EffectiveThicknessCm) continue;

							const FVector PushA = ComputeOutwardPushDirectionFromPrimitive(A, GV);
							const FVector PushB = ComputeOutwardPushDirectionFromPrimitive(B, GV);
							if (PushA.IsNearlyZero() || PushB.IsNearlyZero()) continue;
							// Opposing push vectors confirm the cloth vertex sits inside a vise valley between A and B
							// (rather than outside the exterior side of a shared knee/elbow joint where PushA . PushB > 0).
							if (FVector::DotProduct(PushA, PushB) < -0.25)
							{
								++PinchedVerts;
								const float GapMm = (DistA + DistB) * 10.0f;
								if (GapMm < TightestValleyGapMm)
								{
									TightestValleyGapMm = GapMm;
									WorstPinchPt = GV;
								}
							}
						}

						if (PinchedVerts >= MinPinchVertCount)
						{
							++Report.CrossBonePinchPairCount;
							RestVisualDots.Add({ WorstPinchPt, FColor(255, 0, 220, 255), 3 });
							const float OverlapSeverityMm = FMath::Max((2.0f * EffectiveThicknessCm * 10.0f) - TightestValleyGapMm, 1.0f);
							FPhysicsAssetColliderOffender Off;
							Off.BoneName = FString::Printf(TEXT("%s<->%s"), *A.BoneName.ToString(), *B.BoneName.ToString());
							Off.PrimitiveType = FString::Printf(TEXT("%s+%s"), *A.PrimitiveTypeName, *B.PrimitiveTypeName);
							Off.PrimitiveIndex = A.PrimitiveIndex;
							Off.SourceAssetName = A.SourceAssetName;
							Off.IssueType = TEXT("CROSS_BONE_PINCH");
							Off.SeverityMm = OverlapSeverityMm;
							Off.LocationCm = WorstPinchPt;
							Off.Detail = FString::Printf(
								TEXT("Cross-bone pinch trap between %s:%s[%d] and %s:%s[%d]: %d rest garment verts sit in a %.1f mm valley (< 2*CollisionThickness=%.1f mm) with opposing push normals."),
								*A.BoneName.ToString(), *A.PrimitiveTypeName, A.PrimitiveIndex,
								*B.BoneName.ToString(), *B.PrimitiveTypeName, B.PrimitiveIndex,
								PinchedVerts, TightestValleyGapMm, 2.0f * EffectiveThicknessCm * 10.0f);
							Offenders.Add(MoveTemp(Off));
						}
					}
				}
			}
		}

		// 7. Animated / Live-pose motion envelope check (catches mid-air stride bridge capsules & forefoot hem scoops!)
		struct FPoseFrameEval
		{
			float TimeSec = 0.0f;
			TArray<FTransform> BoneCS;
			bool bUseLiveGpuPositions = false;
			TArray<FVector3f> LiveGpuPositionsCS;
			TArray<FVector3f> LiveGpuNormalsCS;
		};
		TArray<FPoseFrameEval> MotionFrames;

		if (OptionalAnimationAsset != nullptr)
		{
			if (IsValid(OptionalAnimationAsset) &&
				!OptionalAnimationAsset->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject))
			{
				const float Len = FMath::Max(OptionalAnimationAsset->GetPlayLength(), 0.0f);
				const int32 NumSamples = (Len > 1.0e-3f) ? FMath::Clamp(Config.SampleFrameCount, 2, 24) : 1;
				for (int32 f = 0; f < NumSamples; ++f)
				{
					const float T = (NumSamples > 1) ? (Len * static_cast<float>(f) / static_cast<float>(NumSamples - 1)) : 0.0f;
					TArray<FTransform> FrameCS;
					if (TryEvaluateAnimFrameBoneCS(SkelMesh, OptionalAnimationAsset, T, RefCS, FrameCS))
					{
						MotionFrames.Add({ T, MoveTemp(FrameCS) });
					}
				}
			}
			// Fail closed whenever an explicit animation asset was requested but could not be evaluated
			// (e.g. UAnimMontage, additive clip, incompatible skeleton, or CDO) so callers never receive a false PASS!
			if (MotionFrames.Num() == 0)
			{
				return FailClosed(
					TEXT("PHYSICS_ASSET_UNREADABLE_ANIMATION"),
					FString::Printf(TEXT("Requested OptionalAnimationAsset %s cannot be evaluated on %s (montages, additive animations, CDOs, and incompatible skeletons are unsupported)."),
						IsValid(OptionalAnimationAsset) ? *OptionalAnimationAsset->GetName() : TEXT("<invalid>"),
						*SkelMesh->GetName()));
			}
		}
		else if (SkelComp)
		{
			// Support both standalone USkeletalMeshComponent and LeaderPoseComponent followers (SkinnedMeshComponent.cpp:2264),
			// including Virtual Bones (computed from their live Parent CS transform when not directly present).
			const USkinnedMeshComponent* PoseProvider = SkelComp->LeaderPoseComponent.IsValid()
				? SkelComp->LeaderPoseComponent.Get()
				: static_cast<const USkinnedMeshComponent*>(SkelComp);
			if (PoseProvider && PoseProvider->IsRegistered() && PoseProvider->GetNumComponentSpaceTransforms() > 0)
			{
				const bool bIsFollower = (PoseProvider != SkelComp);
				const TArray<int32>& LeaderMap = SkelComp->GetLeaderBoneMap();
				const int32 ProviderBoneCount = PoseProvider->GetNumComponentSpaceTransforms();
				const TBitArray<>& ValidProviderPoses = PoseProvider->GetValidMeshPoseTransforms();
				// UE 5.9 SkeletalMeshComponent.cpp:3630 initializes ValidMeshPoseTransforms to all-false before
				// FinalizeBoneTransform() has evaluated any pose; skip live-pose evaluation rather than ingesting Identity slots.
				const bool bMaskAllocatedAllFalse = (!ValidProviderPoses.IsEmpty() && ValidProviderPoses.Find(true) == INDEX_NONE);
				const bool bHasValidPoseMask = (ValidProviderPoses.Num() == ProviderBoneCount);
				TArray<FTransform> FrameCS = RefCS;
				TBitArray<> BoneResolved(false, NumBones);
				bool bDiffersFromRef = false;
				const int32 RawCount = FMath::Min(RefSkel.GetRawBoneNum(), RefCS.Num());
				auto RecordLiveBone = [&](int32 BoneIndex, FTransform LiveBoneTM)
				{
					LiveBoneTM.NormalizeRotation();
					FrameCS[BoneIndex] = LiveBoneTM;
					BoneResolved[BoneIndex] = true;
					if (FVector::DistSquared(LiveBoneTM.GetLocation(), RefCS[BoneIndex].GetLocation()) > 0.25 ||
						LiveBoneTM.GetRotation().AngularDistance(RefCS[BoneIndex].GetRotation()) > FMath::DegreesToRadians(3.0))
					{
						bDiffersFromRef = true;
					}
				};
				// Pass 1: copy all directly evaluated raw & virtual bone transforms from PoseProvider,
				// skipping LOD-culled Identity slots via GetValidMeshPoseTransforms() (matching SkeletalRender.cpp:458).
				for (int32 b = 0; !bMaskAllocatedAllFalse && b < NumBones; ++b)
				{
					FTransform LiveBoneTM = RefCS[b];
					bool bGotLive = false;
					if (bIsFollower)
					{
						if (LeaderMap.IsValidIndex(b))
						{
							const int32 LeaderBoneIdx = LeaderMap[b];
							if (LeaderBoneIdx >= 0 && LeaderBoneIdx < ProviderBoneCount &&
								(!bHasValidPoseMask || ValidProviderPoses[LeaderBoneIdx]))
							{
								LiveBoneTM = PoseProvider->GetComponentSpaceTransforms()[LeaderBoneIdx];
								bGotLive = !LiveBoneTM.ContainsNaN();
							}
						}
					}
					else if (b < ProviderBoneCount && (!bHasValidPoseMask || ValidProviderPoses[b]))
					{
						LiveBoneTM = PoseProvider->GetComponentSpaceTransforms()[b];
						bGotLive = !LiveBoneTM.ContainsNaN();
					}
					if (bGotLive)
					{
						RecordLiveBone(b, LiveBoneTM);
					}
				}
				// Pass 1b: propagate unmapped raw bones (e.g. follower-only extra bones) from their live parent CS so
				// Pass 2 virtual bones targeting an unmapped raw bone still land cleanly on that target's live CS transform!
				for (int32 b = 0; !bMaskAllocatedAllFalse && b < RawCount; ++b)
				{
					if (BoneResolved[b]) continue;
					const int32 ParentB = RefSkel.GetParentIndex(b);
					if (ParentB != INDEX_NONE && ParentB < b && RefLocal.IsValidIndex(b))
					{
						const FTransform PropagatedTM = RefLocal[b] * FrameCS[ParentB];
						if (!PropagatedTM.ContainsNaN())
						{
							RecordLiveBone(b, PropagatedTM);
						}
					}
					else
					{
						BoneResolved[b] = true; // Root/unparented raw bone stays at valid RefCS[b]
					}
				}
				// Pass 2: resolve unmapped virtual bones in dependency order (handles VBs targeting later VBs or unmapped raw bones!)
				if (!bMaskAllocatedAllFalse && RawCount < NumBones)
				{
					const USkeleton* MeshSkel = SkelMesh->GetSkeleton();
					const int32 MaxPasses = FMath::Max(1, NumBones - RawCount);
					for (int32 Pass = 0; Pass < MaxPasses; ++Pass)
					{
						bool bMadeProgress = false;
						for (int32 b = RawCount; b < NumBones; ++b)
						{
							if (BoneResolved[b]) continue;
							if (MeshSkel)
							{
								const FName VBName = RefSkel.GetBoneName(b);
								for (const FVirtualBone& VB : MeshSkel->GetVirtualBones())
								{
									if (VB.VirtualBoneName == VBName)
									{
										const int32 TargetIdx = RefSkel.FindBoneIndex(VB.TargetBoneName);
										if (TargetIdx >= 0 && TargetIdx < NumBones && BoneResolved[TargetIdx] && !FrameCS[TargetIdx].ContainsNaN())
										{
											RecordLiveBone(b, FrameCS[TargetIdx]);
											bMadeProgress = true;
										}
										break;
									}
								}
							}
						}
						if (!bMadeProgress) break;
					}
					// Fallback for any virtual bone whose target remained unresolved: inherit from live parent CS
					for (int32 b = RawCount; b < NumBones; ++b)
					{
						if (BoneResolved[b]) continue;
						const int32 ParentB = RefSkel.GetParentIndex(b);
						if (ParentB != INDEX_NONE && ParentB < b && RefLocal.IsValidIndex(b))
						{
							const FTransform FallbackTM = RefLocal[b] * FrameCS[ParentB];
							if (!FallbackTM.ContainsNaN())
							{
								RecordLiveBone(b, FallbackTM);
							}
						}
					}
				}
				if (bDiffersFromRef)
				{
					FPoseFrameEval LiveEval;
					LiveEval.TimeSec = 0.0f;
					LiveEval.BoneCS = MoveTemp(FrameCS);
					if (Mesh.bFromRenderData && !SkelComp->GetComponentTransform().GetScale3D().IsNearlyZero())
					{
						FActualGpuMeshReadbackData LiveReadback;
						if (ReadActualGpuSkinCacheGeometryForComponent(SkelComp, LiveReadback) &&
							LiveReadback.bReadFromGpuVram &&
							LiveReadback.bVerticesInRenderOrder &&
							LiveReadback.ActiveLOD == Mesh.ActiveLOD &&
							LiveReadback.WorldPositions.Num() == Mesh.RestPositions.Num())
						{
							// Seed from CPU LBS first so disabled/hidden render sections (!ValidSectionVertexMask[v]) never map World (0,0,0) to -ActorOrigin!
							ComputeSkinnedPositions(Mesh, RefBasesInv, LiveEval.BoneCS, LiveEval.LiveGpuPositionsCS, LiveEval.LiveGpuNormalsCS);
							const FTransform WorldToComp = SkelComp->GetComponentTransform().Inverse();
							for (int32 v = 0; v < LiveReadback.WorldPositions.Num(); ++v)
							{
								if (LiveReadback.ValidSectionVertexMask.IsValidIndex(v) && !LiveReadback.ValidSectionVertexMask[v])
								{
									continue;
								}
								LiveEval.LiveGpuPositionsCS[v] = FVector3f(WorldToComp.TransformPosition(LiveReadback.WorldPositions[v]));
								if (LiveReadback.WorldNormals.IsValidIndex(v) && !LiveReadback.WorldNormals[v].IsNearlyZero())
								{
									LiveEval.LiveGpuNormalsCS[v] = TransformNormalInverseTranspose(WorldToComp, LiveReadback.WorldNormals[v]);
								}
							}
							LiveEval.bUseLiveGpuPositions = true;
							Report.bUsedHardwareRhi = true;
						}
					}
					MotionFrames.Add(MoveTemp(LiveEval));
				}
			}
		}

		TArray<FVector3f> WorstMotionMeshPos;
		TArray<FColoredDot3D> WorstMotionDots;
		bool bHasMotionRender = false;
		TMap<FString, int32> FlaggedMotionPrimToOffenderIdx;

		if (MotionFrames.Num() > 0)
		{
			Report.EvaluatedFrameCount = 1 + MotionFrames.Num();
			TArray<FVector3f> PosedVerts;
			TArray<FVector3f> PosedNormals;
			FSurfaceTriGrid PosedGrid;
			TArray<uint32> PosedStamp;
			uint32 PosedCurStamp = 0u;

			for (const FPoseFrameEval& Frame : MotionFrames)
			{
				if (Frame.bUseLiveGpuPositions && Frame.LiveGpuPositionsCS.Num() == Mesh.RestPositions.Num())
				{
					PosedVerts = Frame.LiveGpuPositionsCS;
					PosedNormals = Frame.LiveGpuNormalsCS;
				}
				else
				{
					ComputeSkinnedPositions(Mesh, RefBasesInv, Frame.BoneCS, PosedVerts, PosedNormals);
				}
				BuildSurfaceTriGrid(PosedVerts, PosedNormals, Mesh.Indices, PosedGrid);

				TArray<FColliderPrimitiveInstance> FramePrims;
				int32 DummyBS = 0;
				ExtractPrimitivesForPhysicsAsset(PrimaryPA, false, RefSkel, Frame.BoneCS, FramePrims, DummyBS);
				if (CompanionPA)
				{
					ExtractPrimitivesForPhysicsAsset(CompanionPA, true, RefSkel, Frame.BoneCS, FramePrims, DummyBS);
				}

				bool bFrameIsNewWorst = false;
				TArray<FColoredDot3D> FrameDots;

				for (const FColliderPrimitiveInstance& Prim : FramePrims)
				{
					float PrimWorstMidAirMm = 0.0f;
					FVector PrimWorstPos = Prim.CenterCS;
					for (const FVector& SPos : Prim.SurfaceSamplesCS)
					{
						float SignedCm = 0.0f;
						float UnsignedCm = 0.0f;
						bool bNearOpenCap = false;
						if (!QuerySignedDistanceToSurface(PosedGrid, SPos, PosedStamp, PosedCurStamp, SignedCm, UnsignedCm, bNearOpenCap))
						{
							continue;
						}
						if (bNearOpenCap) continue;
						const float GapMm = (SignedCm > 0.0f) ? (UnsignedCm * 10.0f) : 0.0f;
						if (GapMm > PrimWorstMidAirMm)
						{
							PrimWorstMidAirMm = GapMm;
							PrimWorstPos = SPos;
						}
						FColor DotCol = FColor(55, 220, 110, 175);
						int32 DotR = 1;
						if (GapMm > SafeMaxMotionMidAirMm)
						{
							DotCol = FColor(255, 40, 190, 245); // magenta mid-air motion protrusion
							DotR = 2;
						}
						else if (GapMm > SafeMaxProtrusionMm)
						{
							DotCol = FColor(255, 130, 35, 215);
						}
						FrameDots.Add({ SPos, DotCol, DotR });
					}

					if (PrimWorstMidAirMm > Report.WorstMotionMidAirGapMm)
					{
						Report.WorstMotionMidAirGapMm = PrimWorstMidAirMm;
						Report.WorstMotionFrameTimeSec = Frame.TimeSec;
						Report.WorstMotionBoneName = Prim.BoneName.ToString();
						bFrameIsNewWorst = true;
					}
					if (PrimWorstMidAirMm > SafeMaxMotionMidAirMm)
					{
						const FString PrimKey = FString::Printf(TEXT("%d:%s:%s:%s:%d"), Prim.bIsCompanion ? 1 : 0, *Prim.SourceAssetName, *Prim.BoneName.ToString(), *Prim.PrimitiveTypeName, Prim.PrimitiveIndex);
						if (const int32* ExistingIdx = FlaggedMotionPrimToOffenderIdx.Find(PrimKey))
						{
							if (Offenders.IsValidIndex(*ExistingIdx) && PrimWorstMidAirMm > Offenders[*ExistingIdx].SeverityMm)
							{
								FPhysicsAssetColliderOffender& Off = Offenders[*ExistingIdx];
								Off.SeverityMm = PrimWorstMidAirMm;
								Off.WorstTimeSec = Frame.TimeSec;
								Off.LocationCm = PrimWorstPos;
								Off.Detail = FString::Printf(TEXT("%s[%d] on %s sweeps %.1f mm into mid-air away from posed skin at t=%.2fs (limit %.1f mm)."),
									*Prim.PrimitiveTypeName, Prim.PrimitiveIndex, *Off.BoneName, PrimWorstMidAirMm, Frame.TimeSec, SafeMaxMotionMidAirMm);
							}
						}
						else
						{
							++Report.MotionMidAirPrimitiveCount;
							FPhysicsAssetColliderOffender Off;
							Off.BoneName = Prim.BoneName.ToString();
							Off.PrimitiveType = Prim.PrimitiveTypeName;
							Off.PrimitiveIndex = Prim.PrimitiveIndex;
							Off.SourceAssetName = Prim.SourceAssetName;
							Off.IssueType = TEXT("MIDAIR_IN_MOTION");
							Off.SeverityMm = PrimWorstMidAirMm;
							Off.WorstTimeSec = Frame.TimeSec;
							Off.LocationCm = PrimWorstPos;
							Off.Detail = FString::Printf(TEXT("%s[%d] on %s sweeps %.1f mm into mid-air away from posed skin at t=%.2fs (limit %.1f mm)."),
								*Prim.PrimitiveTypeName, Prim.PrimitiveIndex, *Off.BoneName, PrimWorstMidAirMm, Frame.TimeSec, SafeMaxMotionMidAirMm);
							const int32 NewIdx = Offenders.Add(MoveTemp(Off));
							FlaggedMotionPrimToOffenderIdx.Add(PrimKey, NewIdx);
						}
					}
				}
				if (bFrameIsNewWorst || !bHasMotionRender)
				{
					WorstMotionMeshPos = PosedVerts;
					WorstMotionDots = MoveTemp(FrameDots);
					bHasMotionRender = true;
				}
			}
		}

		// 8. Sort TopOffenders & assemble failure codes
		Offenders.Sort([](const FPhysicsAssetColliderOffender& A, const FPhysicsAssetColliderOffender& B)
		{
			return A.SeverityMm > B.SeverityMm;
		});
		if (Offenders.Num() > 12)
		{
			Offenders.SetNum(12);
		}
		Report.TopOffenders = MoveTemp(Offenders);

		if (Report.CenterOutsideGarmentPrimitiveCount > 0) Report.FailureCodes.AddUnique(TEXT("COLLIDER_CENTER_OUTSIDE_REST_GARMENT_NORMAL_FLIP"));
		if (Report.CrossBonePinchPairCount > 0) Report.FailureCodes.AddUnique(TEXT("COLLIDER_CROSS_BONE_PINCH_TRAP"));
		if (Report.TrappedInsideGarmentPrimitiveCount > 0) Report.FailureCodes.AddUnique(TEXT("COLLIDER_TRAPPED_INSIDE_GARMENT_AT_FRAME0"));
		if (Report.SternumBridgeExposedPrimitiveCount > 0) Report.FailureCodes.AddUnique(TEXT("COLLIDER_STERNUM_BRIDGE_EXPOSED_ABOVE_APERTURE"));
		if (Report.GuillotineTruncatedTaperedCapsuleCount > 0) Report.FailureCodes.AddUnique(TEXT("COLLIDER_TAPERED_CAPSULE_GUILLOTINE_TRUNCATION"));
		if (Report.OvershootPrimitiveCount > 0) Report.FailureCodes.AddUnique(TEXT("COLLIDER_SKIN_OVERSHOOT_BULGE"));
		if (Report.MotionMidAirPrimitiveCount > 0) Report.FailureCodes.AddUnique(TEXT("COLLIDER_MIDAIR_PROTRUSION_IN_MOTION"));
		if (Report.StepCliffCount > 0) Report.FailureCodes.AddUnique(TEXT("COLLIDER_LONGITUDINAL_STEP_CLIFF"));
		if (Report.DuplicateColliderPairCount > 0) Report.FailureCodes.AddUnique(TEXT("COLLIDER_DUPLICATE_OVERLAP"));
		if (Report.UncoveredSkinVertexCount > 0) Report.FailureCodes.AddUnique(TEXT("COLLIDER_UNCOVERED_LIMB_GAP"));

		Report.bPassed = (Report.FailureCodes.Num() == 0);
		Report.FailureCode = Report.bPassed ? TEXT("NONE") : Report.FailureCodes[0];

		// 9. Optional 4-panel pure-C++ orthographic diagnostic strip PNG
		if (!Config.OptionalDiagnosticStripPngPath.IsEmpty())
		{
			const int32 Res = FMath::Clamp(Config.StripResolution, 160, 1024);
			const int32 FooterH = 26;
			const int32 StripW = Res * 4;
			const int32 StripH = Res + FooterH;

			TArray<FColor> P1, P2, P3, P4;
			RenderOrthoColliderPanel(
				Mesh.RestPositions, Mesh.Indices, RestVisualDots, CombinedVisualBounds,
				-CharFwd, -CharLeft, CharUp, Res,
				TEXT("1 FRONT COLLIDERS"),
				FString::Printf(TEXT("MAX=+%.1fMM UNCOV=%.1fMM"), Report.WorstColliderSkinProtrusionMm, Report.WorstUncoveredSkinMm),
				P1);
			RenderOrthoColliderPanel(
				Mesh.RestPositions, Mesh.Indices, RestVisualDots, CombinedVisualBounds,
				-CharLeft, CharFwd, CharUp, Res,
				TEXT("2 SIDE PROFILE"),
				FString::Printf(TEXT("STEP=%.1fMM DUP=%d"), Report.WorstLongitudinalStepCliffMm, Report.DuplicateColliderPairCount),
				P2);
			RenderOrthoColliderPanel(
				Mesh.RestPositions, Mesh.Indices, RestVisualDots, CombinedVisualBounds,
				CharFwd, CharLeft, CharUp, Res,
				TEXT("3 BACK PROFILE"),
				FString::Printf(TEXT("OVERSHOOT=%d PRIMS=%d"), Report.OvershootPrimitiveCount, Report.AuditedPrimitiveCount),
				P3);
			if (bHasMotionRender)
			{
				FBox MotionBounds = CombinedVisualBounds;
				for (const FVector3f& V : WorstMotionMeshPos)
				{
					if (!V.ContainsNaN() && V.GetAbsMax() < 1.0e5f) MotionBounds += FVector(V);
				}
				for (const FColoredDot3D& Dot : WorstMotionDots)
				{
					if (!Dot.Pos.ContainsNaN() && Dot.Pos.GetAbsMax() < 1.0e5) MotionBounds += Dot.Pos;
				}
				RenderOrthoColliderPanel(
					WorstMotionMeshPos, Mesh.Indices, WorstMotionDots, MotionBounds,
					-CharLeft, CharFwd, CharUp, Res,
					TEXT("4 MOTION ENVELOPE"),
					FString::Printf(TEXT("MIDAIR=%.1fMM T=%.2fS"), Report.WorstMotionMidAirGapMm, Report.WorstMotionFrameTimeSec),
					P4);
			}
			else
			{
				RenderOrthoColliderPanel(
					Mesh.RestPositions, Mesh.Indices, RestVisualDots, CombinedVisualBounds,
					-CharUp, -CharLeft, -CharFwd, Res,
					TEXT("4 OVERHEAD PLAN"),
					FString::Printf(TEXT("P95=+%.1fMM STATUS=%s"), Report.P95ColliderSkinProtrusionMm, Report.bPassed ? TEXT("PASS") : TEXT("FAIL")),
					P4);
			}

			TArray<FColor> Strip;
			Strip.Init(FColor(14, 16, 22, 255), StripW * StripH);
			const TArray<FColor>* Panels[4] = { &P1, &P2, &P3, &P4 };
			for (int32 p = 0; p < 4; ++p)
			{
				const TArray<FColor>& Src = *Panels[p];
				for (int32 y = 0; y < Res; ++y)
				{
					FMemory::Memcpy(&Strip[y * StripW + p * Res], &Src[y * Res], static_cast<SIZE_T>(Res) * sizeof(FColor));
				}
			}
			const FString Footer = FString::Printf(TEXT("PHYSICS ASSET OPTICS | %s | PA=%s | %s | OVR=%.1fMM STEP=%.1fMM UNCOV=%.1fMM DUP=%d MOT=%.1fMM"),
				Report.bPassed ? TEXT("PASS") : *Report.FailureCode,
				*Report.PhysicsAssetName,
				*Report.TargetName,
				Report.WorstColliderSkinProtrusionMm,
				Report.WorstLongitudinalStepCliffMm,
				Report.WorstUncoveredSkinMm,
				Report.DuplicateColliderPairCount,
				Report.WorstMotionMidAirGapMm);
			DrawBitmapText(Strip, StripW, StripH, Footer, 8, Res + 8, Report.bPassed ? FColor(110, 235, 145, 255) : FColor(255, 110, 110, 255), 1);

			const FString OutDir = FPaths::GetPath(Config.OptionalDiagnosticStripPngPath);
			if (!OutDir.IsEmpty())
			{
				IFileManager::Get().MakeDirectory(*OutDir, true);
			}
			if (SaveColorBufferToPng(Config.OptionalDiagnosticStripPngPath, StripW, StripH, Strip))
			{
				Report.DiagnosticStripPngPath = Config.OptionalDiagnosticStripPngPath;
			}
		}

		// 10. Serialize JSON & SummaryLog
		TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
		Root->SetBoolField(TEXT("passed"), Report.bPassed);
		Root->SetStringField(TEXT("targetName"), Report.TargetName);
		Root->SetStringField(TEXT("physicsAssetName"), Report.PhysicsAssetName);
		Root->SetStringField(TEXT("companionPhysicsAssetName"), Report.CompanionPhysicsAssetName);
		Root->SetStringField(TEXT("failureCode"), Report.FailureCode);
		TArray<TSharedPtr<FJsonValue>> CodesJson;
		for (const FString& C : Report.FailureCodes) CodesJson.Add(MakeShared<FJsonValueString>(C));
		Root->SetArrayField(TEXT("failureCodes"), CodesJson);
		Root->SetBoolField(TEXT("usedHardwareRhi"), Report.bUsedHardwareRhi);
		Root->SetBoolField(TEXT("appliedActiveMorphTargets"), Report.bAppliedActiveMorphTargets);
		Root->SetStringField(TEXT("garmentTargetName"), Report.GarmentTargetName);
		Root->SetNumberField(TEXT("evaluatedLod"), Report.EvaluatedLod);
		Root->SetNumberField(TEXT("auditedBodySetupCount"), Report.AuditedBodySetupCount);
		Root->SetNumberField(TEXT("auditedPrimitiveCount"), Report.AuditedPrimitiveCount);
		Root->SetNumberField(TEXT("companionPrimitiveCount"), Report.CompanionPrimitiveCount);
		Root->SetNumberField(TEXT("evaluatedFrameCount"), Report.EvaluatedFrameCount);
		Root->SetNumberField(TEXT("worstColliderSkinProtrusionMm"), Report.WorstColliderSkinProtrusionMm);
		Root->SetNumberField(TEXT("p95ColliderSkinProtrusionMm"), Report.P95ColliderSkinProtrusionMm);
		Root->SetNumberField(TEXT("overshootPrimitiveCount"), Report.OvershootPrimitiveCount);
		Root->SetStringField(TEXT("worstOvershootBoneName"), Report.WorstOvershootBoneName);
		Root->SetNumberField(TEXT("worstUncoveredSkinMm"), Report.WorstUncoveredSkinMm);
		Root->SetNumberField(TEXT("uncoveredSkinVertexCount"), Report.UncoveredSkinVertexCount);
		Root->SetStringField(TEXT("worstUncoveredBoneName"), Report.WorstUncoveredBoneName);
		Root->SetNumberField(TEXT("worstLongitudinalStepCliffMm"), Report.WorstLongitudinalStepCliffMm);
		Root->SetNumberField(TEXT("stepCliffCount"), Report.StepCliffCount);
		Root->SetStringField(TEXT("worstStepCliffBoneName"), Report.WorstStepCliffBoneName);
		Root->SetNumberField(TEXT("duplicateColliderPairCount"), Report.DuplicateColliderPairCount);
		Root->SetNumberField(TEXT("guillotineTruncatedTaperedCapsuleCount"), Report.GuillotineTruncatedTaperedCapsuleCount);
		Root->SetNumberField(TEXT("centerOutsideGarmentPrimitiveCount"), Report.CenterOutsideGarmentPrimitiveCount);
		Root->SetNumberField(TEXT("crossBonePinchPairCount"), Report.CrossBonePinchPairCount);
		Root->SetNumberField(TEXT("trappedInsideGarmentPrimitiveCount"), Report.TrappedInsideGarmentPrimitiveCount);
		Root->SetNumberField(TEXT("concavityBridgeExemptSampleCount"), Report.ConcavityBridgeExemptSampleCount);
		Root->SetNumberField(TEXT("outOfGarmentExcludedSkinVertexCount"), Report.OutOfGarmentExcludedSkinVertexCount);
		Root->SetBoolField(TEXT("detectedAnteriorNecklineAperture"), Report.bDetectedAnteriorNecklineAperture);
		Root->SetNumberField(TEXT("detectedAnteriorNecklineApertureZCm"), Report.DetectedAnteriorNecklineApertureZCm);
		Root->SetNumberField(TEXT("sternumBridgeExposedAboveApertureMm"), Report.SternumBridgeExposedAboveApertureMm);
		Root->SetNumberField(TEXT("sternumBridgeExposedPrimitiveCount"), Report.SternumBridgeExposedPrimitiveCount);
		Root->SetNumberField(TEXT("worstMotionMidAirGapMm"), Report.WorstMotionMidAirGapMm);
		Root->SetNumberField(TEXT("worstMotionFrameTimeSec"), Report.WorstMotionFrameTimeSec);
		Root->SetNumberField(TEXT("motionMidAirPrimitiveCount"), Report.MotionMidAirPrimitiveCount);
		Root->SetStringField(TEXT("worstMotionBoneName"), Report.WorstMotionBoneName);
		Root->SetStringField(TEXT("diagnosticStripPngPath"), Report.DiagnosticStripPngPath);
		TArray<TSharedPtr<FJsonValue>> OffJson;
		for (const FPhysicsAssetColliderOffender& Off : Report.TopOffenders)
		{
			TSharedRef<FJsonObject> Obj = MakeShared<FJsonObject>();
			Obj->SetStringField(TEXT("boneName"), Off.BoneName);
			Obj->SetStringField(TEXT("primitiveType"), Off.PrimitiveType);
			Obj->SetNumberField(TEXT("primitiveIndex"), Off.PrimitiveIndex);
			Obj->SetStringField(TEXT("sourceAssetName"), Off.SourceAssetName);
			Obj->SetStringField(TEXT("issueType"), Off.IssueType);
			Obj->SetNumberField(TEXT("severityMm"), Off.SeverityMm);
			Obj->SetNumberField(TEXT("worstTimeSec"), Off.WorstTimeSec);
			Obj->SetStringField(TEXT("detail"), Off.Detail);
			OffJson.Add(MakeShared<FJsonValueObject>(Obj));
		}
		Root->SetArrayField(TEXT("topOffenders"), OffJson);
		const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Report.SummaryJson);
		FJsonSerializer::Serialize(Root, Writer);

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — PhysicsAssetOptics] %s (%s) | Target=%s PA=%s%s%s | Setups=%d Prims=%d(+%d) Frames=%d Morph=%s | Protrusion=%.1fmm(P95=%.1fmm,Ovr=%d) Uncovered=%.1fmm(%dV) StepCliff=%.1fmm(%d) Dup=%d Guillotine=%d Flip=%d Pinch=%d Trapped=%d MotionMidAir=%.1fmm(%d)"),
			Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
			*Report.FailureCode,
			*Report.TargetName,
			*Report.PhysicsAssetName,
			CompanionPA ? *FString::Printf(TEXT("+%s"), *CompanionPA->GetName()) : TEXT(""),
			!Report.GarmentTargetName.IsEmpty() ? *FString::Printf(TEXT(" Garment=%s"), *Report.GarmentTargetName) : TEXT(""),
			Report.AuditedBodySetupCount,
			Report.AuditedPrimitiveCount,
			Report.CompanionPrimitiveCount,
			Report.EvaluatedFrameCount,
			Report.bAppliedActiveMorphTargets ? TEXT("true") : TEXT("false"),
			Report.WorstColliderSkinProtrusionMm,
			Report.P95ColliderSkinProtrusionMm,
			Report.OvershootPrimitiveCount,
			Report.WorstUncoveredSkinMm,
			Report.UncoveredSkinVertexCount,
			Report.WorstLongitudinalStepCliffMm,
			Report.StepCliffCount,
			Report.DuplicateColliderPairCount,
			Report.GuillotineTruncatedTaperedCapsuleCount,
			Report.CenterOutsideGarmentPrimitiveCount,
			Report.CrossBonePinchPairCount,
			Report.TrappedInsideGarmentPrimitiveCount,
			Report.WorstMotionMidAirGapMm,
			Report.MotionMidAirPrimitiveCount);

		return Report;
	}
}

#endif // ADO_WITH_PHYSICS_ASSET_OPTICS

// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ Skeletal Skin-Weight Contamination & 3-Stage Deformation Attribution Data Optics slice.

#include "ADO/ADO_SkinWeightOptics.h"

#if ADO_WITH_SKIN_WEIGHT_OPTICS

#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "Animation/AnimComposite.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimSequenceBase.h"
#include "Animation/AnimationAsset.h"
#include "Animation/AnimationPoseData.h"
#include "Animation/AttributesRuntime.h"
#include "Animation/Skeleton.h"
#include "BoneContainer.h"
#include "BonePose.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkinnedAsset.h"
#include "HAL/FileManager.h"
#include "MeshDescription.h"
#include "Misc/App.h"
#include "Misc/MemStack.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "RHI.h"
#include "ReferenceSkeleton.h"
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "Rendering/SkinWeightVertexBuffer.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "SkeletalMeshAttributes.h"
#include "StaticMeshAttributes.h"

namespace ADO_NS
{
	namespace SkinWeightOpticsInternal
	{
		constexpr float kMaxReasonableCoordCm = 1.0e6f;
		constexpr float kWeightNormalizeLow = 0.96f;
		constexpr float kWeightNormalizeHigh = 1.04f;
		constexpr float kDegenerateTriAreaSqCm4 = 1.0e-8f;
		// Tolerance for 27-neighbor UV/sewing seam coincident vertex welding (cm).
		constexpr float kWeldTolCm = 0.02f;

		struct FBoneInfluence
		{
			int32 BoneIndex = INDEX_NONE;
			float Weight = 0.0f;
		};

		struct FExtractedSkinMesh
		{
			bool bValid = false;
			bool bVerticesInRenderOrder = false;
			int32 ActiveLOD = 0;
			TArray<FVector3f> RestPositions;
			TArray<FVector3f> RestVertexNormals;
			TArray<FVector3f> RestTriAuthoredNormals;
			TArray<uint32> Indices;
			TArray<bool> ValidVertexMask;
			TArray<TArray<FBoneInfluence, TInlineAllocator<8>>> Influences;
			TArray<float> RawWeightSums;
			int32 MaxInfluencesObserved = 0;
		};

		static int32 GetRawForcedLodModel(const USkinnedMeshComponent* Comp)
		{
			if (!Comp) return 0;
			PRAGMA_DISABLE_DEPRECATION_WARNINGS
			return Comp->ForcedLodModel;
			PRAGMA_ENABLE_DEPRECATION_WARNINGS
		}

		enum class EBodyRegion : uint8
		{
			Unknown = 0,
			Root,
			TorsoSpine,
			HeadNeck,
			LeftClavicle,
			RightClavicle,
			LeftUpperArm,
			RightUpperArm,
			LeftLowerArmHand,
			RightLowerArmHand,
			LeftLeg,
			RightLeg
		};

		static FString BodyRegionToString(EBodyRegion R)
		{
			switch (R)
			{
			case EBodyRegion::Root: return TEXT("Root");
			case EBodyRegion::TorsoSpine: return TEXT("TorsoSpine");
			case EBodyRegion::HeadNeck: return TEXT("HeadNeck");
			case EBodyRegion::LeftClavicle: return TEXT("LeftClavicle");
			case EBodyRegion::RightClavicle: return TEXT("RightClavicle");
			case EBodyRegion::LeftUpperArm: return TEXT("LeftUpperArm");
			case EBodyRegion::RightUpperArm: return TEXT("RightUpperArm");
			case EBodyRegion::LeftLowerArmHand: return TEXT("LeftLowerArmHand");
			case EBodyRegion::RightLowerArmHand: return TEXT("RightLowerArmHand");
			case EBodyRegion::LeftLeg: return TEXT("LeftLeg");
			case EBodyRegion::RightLeg: return TEXT("RightLeg");
			default: return TEXT("Other");
			}
		}

		// Tokenize a bone name on non-alphanumeric separators plus camelCase boundaries.
		static TArray<FString> TokenizeBoneName(const FName BoneName)
		{
			const FString Raw = BoneName.ToString();
			TArray<FString> Tokens;
			FString Cur;
			for (int32 i = 0; i < Raw.Len(); ++i)
			{
				const TCHAR Ch = Raw[i];
				if (!FChar::IsAlnum(Ch))
				{
					if (!Cur.IsEmpty())
					{
						Tokens.Add(Cur.ToLower());
						Cur.Reset();
					}
					continue;
				}
				if (!Cur.IsEmpty() && FChar::IsUpper(Ch) && FChar::IsLower(Raw[i - 1]))
				{
					Tokens.Add(Cur.ToLower());
					Cur.Reset();
				}
				Cur.AppendChar(Ch);
			}
			if (!Cur.IsEmpty())
			{
				Tokens.Add(Cur.ToLower());
			}
			return Tokens;
		}

		// Returns -1 for Left, +1 for Right, 0 for Center/Unknown across UE5, Mixamo, Unity, Rigify, and Biped conventions.
		static int32 DetectBoneSide(const FName BoneName, const TArray<FString>& Tokens)
		{
			for (int32 i = Tokens.Num() - 1; i >= 0; --i)
			{
				const FString& T = Tokens[i];
				if (T == TEXT("l") || T == TEXT("left") || T == TEXT("lf"))
				{
					return -1;
				}
				if (T == TEXT("r") || T == TEXT("right") || T == TEXT("rt"))
				{
					return +1;
				}
			}
			const FString Low = BoneName.ToString().ToLower();
			if (Low.StartsWith(TEXT("left")) || Low.Contains(TEXT("leftarm")) || Low.Contains(TEXT("leftforearm")) ||
				Low.Contains(TEXT("lefthand")) || Low.Contains(TEXT("leftupleg")) || Low.Contains(TEXT("leftleg")) ||
				Low.Contains(TEXT("leftfoot")) || Low.Contains(TEXT("leftshoulder")))
			{
				return -1;
			}
			if (Low.StartsWith(TEXT("right")) || Low.Contains(TEXT("rightarm")) || Low.Contains(TEXT("rightforearm")) ||
				Low.Contains(TEXT("righthand")) || Low.Contains(TEXT("rightupleg")) || Low.Contains(TEXT("rightleg")) ||
				Low.Contains(TEXT("rightfoot")) || Low.Contains(TEXT("rightshoulder")))
			{
				return +1;
			}
			return 0;
		}

		static bool HasAnyToken(const TArray<FString>& Tokens, std::initializer_list<const TCHAR*> Targets)
		{
			for (const FString& Tok : Tokens)
			{
				for (const TCHAR* Target : Targets)
				{
					if (Tok == Target)
					{
						return true;
					}
				}
			}
			return false;
		}

		static bool IsLowerArmBoneName(const FString& Low, const TArray<FString>& Tokens)
		{
			return HasAnyToken(Tokens, { TEXT("lowerarm"), TEXT("forearm"), TEXT("elbow") }) ||
				Low.Contains(TEXT("lowerarm")) || Low.Contains(TEXT("forearm")) ||
				(HasAnyToken(Tokens, { TEXT("arm") }) && HasAnyToken(Tokens, { TEXT("lower"), TEXT("fore") }));
		}

		static bool IsUpperLegBoneName(const FString& Low, const TArray<FString>& Tokens)
		{
			return HasAnyToken(Tokens, { TEXT("thigh"), TEXT("upleg"), TEXT("upperleg"), TEXT("femur") }) ||
				Low.Contains(TEXT("thigh")) || Low.Contains(TEXT("upleg")) || Low.Contains(TEXT("upperleg")) ||
				(HasAnyToken(Tokens, { TEXT("leg") }) && HasAnyToken(Tokens, { TEXT("upper"), TEXT("up") }));
		}

		static bool IsLowerLegBoneName(const FString& Low, const TArray<FString>& Tokens)
		{
			return HasAnyToken(Tokens, { TEXT("calf"), TEXT("shin"), TEXT("lowerleg"), TEXT("knee") }) ||
				Low.Contains(TEXT("calf")) || Low.Contains(TEXT("shin")) || Low.Contains(TEXT("lowerleg")) ||
				(HasAnyToken(Tokens, { TEXT("leg") }) && HasAnyToken(Tokens, { TEXT("lower"), TEXT("low") }));
		}

		static bool IsHelperOrCorrectiveBoneName(const FName BoneName)
		{
			const FString Low = BoneName.ToString().ToLower();
			const TArray<FString> Toks = TokenizeBoneName(BoneName);
			return Low.Contains(TEXT("ik_")) || Low.StartsWith(TEXT("ik")) ||
				Low.StartsWith(TEXT("vb ")) || Low.StartsWith(TEXT("vb_")) ||
				Low.Contains(TEXT("twist")) || Low.Contains(TEXT("corrective")) ||
				Low.Contains(TEXT("bicep")) || Low.Contains(TEXT("tricep")) ||
				Low.Contains(TEXT("pectoral")) || Low.Contains(TEXT("breast")) ||
				Low.Contains(TEXT("latissimus")) ||
				HasAnyToken(Toks, { TEXT("vb"), TEXT("ik"), TEXT("twist"), TEXT("corrective"), TEXT("fwd"), TEXT("bck"), TEXT("in"), TEXT("out"), TEXT("bicep"), TEXT("tricep"), TEXT("pec"), TEXT("pectoral"), TEXT("pectoralis"), TEXT("breast"), TEXT("latissimus"), TEXT("weapon"), TEXT("prop"), TEXT("target"), TEXT("slot") });
		}

		static EBodyRegion ClassifyBoneRegionByName(const FName BoneName)
		{
			const FString Low = BoneName.ToString().ToLower();
			const TArray<FString> Tokens = TokenizeBoneName(BoneName);
			const int32 Side = DetectBoneSide(BoneName, Tokens);

			if (Low == TEXT("root") || HasAnyToken(Tokens, { TEXT("root"), TEXT("ik") }))
			{
				if (Low == TEXT("root"))
				{
					return EBodyRegion::Root;
				}
			}

			// Facial / head / neck bones
			if (Low.StartsWith(TEXT("facial_")) ||
				HasAnyToken(Tokens, { TEXT("head"), TEXT("neck"), TEXT("jaw"), TEXT("eye"), TEXT("ear"), TEXT("chin"), TEXT("brow"), TEXT("lip"), TEXT("nose"), TEXT("tongue"), TEXT("cheek") }))
			{
				return EBodyRegion::HeadNeck;
			}

			// Torso-wall MetaHuman pectoral/latissimus/breast bones stay TorsoSpine even when named clavicle_pec_l or spine_04_latissimus_l.
			if (HasAnyToken(Tokens, { TEXT("pec"), TEXT("pectoral"), TEXT("pectoralis"), TEXT("breast"), TEXT("latissimus"), TEXT("rib"), TEXT("sternum"), TEXT("abdom"), TEXT("belly"), TEXT("waist"), TEXT("chest"), TEXT("torso"), TEXT("pelvis"), TEXT("hips"), TEXT("hip"), TEXT("glute"), TEXT("butt"), TEXT("spine") }) ||
				Low.Contains(TEXT("spine")) || Low.Contains(TEXT("pelvis")) || Low.Contains(TEXT("pectoral")) || Low.Contains(TEXT("breast")))
			{
				// Guard against "hips" vs "hip_l" thigh-proxy only when thigh/leg is also absent.
				if (!HasAnyToken(Tokens, { TEXT("thigh"), TEXT("calf"), TEXT("shin"), TEXT("knee"), TEXT("foot"), TEXT("ankle"), TEXT("toe") }))
				{
					return EBodyRegion::TorsoSpine;
				}
			}

			// Clavicle / shoulder bridge
			if (HasAnyToken(Tokens, { TEXT("clavicle"), TEXT("collar"), TEXT("shoulder"), TEXT("scapula") }) ||
				Low.Contains(TEXT("clavicle")) || Low.Contains(TEXT("shoulder")))
			{
				if (Side < 0) return EBodyRegion::LeftClavicle;
				if (Side > 0) return EBodyRegion::RightClavicle;
				return EBodyRegion::TorsoSpine;
			}

			// Lower arm, wrist, hand, fingers (supports camelCase & underscore names: lowerarm_l, lower_arm_l, fore_arm_l, LeftForeArm)
			if (IsLowerArmBoneName(Low, Tokens) ||
				HasAnyToken(Tokens, { TEXT("hand"), TEXT("wrist"), TEXT("thumb"), TEXT("index"), TEXT("middle"), TEXT("ring"), TEXT("pinky"), TEXT("finger"), TEXT("metacarpal"), TEXT("carpal"), TEXT("palm") }) ||
				Low.Contains(TEXT("hand")) || Low.Contains(TEXT("wrist")))
			{
				if (Side < 0) return EBodyRegion::LeftLowerArmHand;
				if (Side > 0) return EBodyRegion::RightLowerArmHand;
			}

			// Upper arm / bicep / tricep / deltoid
			if (HasAnyToken(Tokens, { TEXT("upperarm"), TEXT("arm"), TEXT("bicep"), TEXT("tricep"), TEXT("deltoid"), TEXT("humerus") }) ||
				Low.Contains(TEXT("upperarm")) || Low.Contains(TEXT("bicep")))
			{
				// MetaHuman upperarm_fwd / upperarm_in / upperarm_bck / upperarm_out sit right on the shoulder/armpit crease.
				if (HasAnyToken(Tokens, { TEXT("fwd"), TEXT("in"), TEXT("bck"), TEXT("out") }))
				{
					if (Side < 0) return EBodyRegion::LeftClavicle;
					if (Side > 0) return EBodyRegion::RightClavicle;
				}
				if (Side < 0) return EBodyRegion::LeftUpperArm;
				if (Side > 0) return EBodyRegion::RightUpperArm;
			}

			// Legs / thighs / calves / feet
			if (HasAnyToken(Tokens, { TEXT("thigh"), TEXT("upleg"), TEXT("femur"), TEXT("calf"), TEXT("shin"), TEXT("knee"), TEXT("lowerleg"), TEXT("leg"), TEXT("foot"), TEXT("ankle"), TEXT("ball"), TEXT("toe"), TEXT("heel") }) ||
				Low.Contains(TEXT("thigh")) || Low.Contains(TEXT("upleg")) || Low.Contains(TEXT("calf")) || Low.Contains(TEXT("foot")))
			{
				if (Side < 0) return EBodyRegion::LeftLeg;
				if (Side > 0) return EBodyRegion::RightLeg;
			}

			return EBodyRegion::Unknown;
		}

		struct FSkeletonAnalysis
		{
			int32 NumBones = 0;
			int32 NumRawBones = 0;
			TArray<FName> BoneNames;
			TArray<int32> ParentIndices;
			TArray<int32> Depths;
			TArray<FTransform> RefCS;
			TArray<FMatrix44f> RefBasesInv;
			TArray<EBodyRegion> Regions;
			TArray<FVector3f> SegHead;
			TArray<FVector3f> SegTail;
			TArray<float> SegLenCm;
			TArray<bool> bIsStructuralSegment;
			TArray<bool> bIsHelperOrCorrective;

			// Skeleton-derived orthonormal character axes in component space (never hardcoded world axes).
			FVector CharUp = FVector(0.0, 0.0, 1.0);
			FVector CharLeft = FVector(1.0, 0.0, 0.0);
			FVector CharFwd = FVector(0.0, 1.0, 0.0);
			float CharacterHeightCm = 170.0f;

			// Canonical limb root bone indices for synthetic stress poses (INDEX_NONE if absent).
			int32 PelvisIdx = INDEX_NONE;
			int32 SpineTopIdx = INDEX_NONE;
			int32 ClavicleLIdx = INDEX_NONE;
			int32 ClavicleRIdx = INDEX_NONE;
			int32 UpperArmLIdx = INDEX_NONE;
			int32 UpperArmRIdx = INDEX_NONE;
			int32 LowerArmLIdx = INDEX_NONE;
			int32 LowerArmRIdx = INDEX_NONE;
			int32 ThighLIdx = INDEX_NONE;
			int32 ThighRIdx = INDEX_NONE;
			int32 CalfLIdx = INDEX_NONE;
			int32 CalfRIdx = INDEX_NONE;

			int32 GetTreeDistance(int32 A, int32 B, int32* OutDepthFromLcaA = nullptr, int32* OutDepthFromLcaB = nullptr) const
			{
				if (A == B)
				{
					if (OutDepthFromLcaA) *OutDepthFromLcaA = 0;
					if (OutDepthFromLcaB) *OutDepthFromLcaB = 0;
					return 0;
				}
				if (!ParentIndices.IsValidIndex(A) || !ParentIndices.IsValidIndex(B))
				{
					if (OutDepthFromLcaA) *OutDepthFromLcaA = 99;
					if (OutDepthFromLcaB) *OutDepthFromLcaB = 99;
					return 99;
				}
				int32 CurA = A;
				int32 CurB = B;
				int32 StepsA = 0;
				int32 StepsB = 0;
				while (Depths[CurA] > Depths[CurB] && ParentIndices[CurA] != INDEX_NONE)
				{
					CurA = ParentIndices[CurA];
					++StepsA;
				}
				while (Depths[CurB] > Depths[CurA] && ParentIndices[CurB] != INDEX_NONE)
				{
					CurB = ParentIndices[CurB];
					++StepsB;
				}
				while (CurA != CurB && ParentIndices[CurA] != INDEX_NONE && ParentIndices[CurB] != INDEX_NONE)
				{
					CurA = ParentIndices[CurA];
					CurB = ParentIndices[CurB];
					++StepsA;
					++StepsB;
				}
				if (OutDepthFromLcaA) *OutDepthFromLcaA = StepsA;
				if (OutDepthFromLcaB) *OutDepthFromLcaB = StepsB;
				return (CurA == CurB) ? (StepsA + StepsB) : 99;
			}
		};

		static FSkeletonAnalysis AnalyzeSkeleton(const USkinnedAsset* SkinnedAsset)
		{
			FSkeletonAnalysis Sk;
			if (!SkinnedAsset)
			{
				return Sk;
			}

			const FReferenceSkeleton& RefSkel = SkinnedAsset->GetRefSkeleton();
			const int32 NumBones = RefSkel.GetNum();
			Sk.NumBones = NumBones;
			Sk.NumRawBones = RefSkel.GetRawBoneNum();
			if (NumBones <= 0)
			{
				return Sk;
			}

			Sk.BoneNames.SetNum(NumBones);
			Sk.ParentIndices.SetNum(NumBones);
			Sk.Depths.SetNumZeroed(NumBones);
			Sk.RefCS.SetNum(NumBones);
			Sk.RefBasesInv.SetNum(NumBones);
			Sk.Regions.SetNum(NumBones);
			Sk.SegHead.SetNum(NumBones);
			Sk.SegTail.SetNum(NumBones);
			Sk.SegLenCm.SetNumZeroed(NumBones);
			Sk.bIsStructuralSegment.Init(false, NumBones);
			Sk.bIsHelperOrCorrective.Init(false, NumBones);

			const TArray<FTransform>& RefLocal = RefSkel.GetRefBonePose();
			const TArray<FMatrix44f>& AssetInvBases = SkinnedAsset->GetRefBasesInvMatrix();

			TArray<TArray<int32>> Children;
			Children.SetNum(NumBones);

			for (int32 b = 0; b < NumBones; ++b)
			{
				Sk.BoneNames[b] = RefSkel.GetBoneName(b);
				const int32 P = RefSkel.GetParentIndex(b);
				Sk.ParentIndices[b] = P;
				if (P != INDEX_NONE && P < b)
				{
					Sk.Depths[b] = Sk.Depths[P] + 1;
					Sk.RefCS[b] = RefLocal[b] * Sk.RefCS[P];
					Children[P].Add(b);
				}
				else
				{
					Sk.Depths[b] = 0;
					Sk.RefCS[b] = RefLocal.IsValidIndex(b) ? RefLocal[b] : FTransform::Identity;
				}
				Sk.RefCS[b].NormalizeRotation();

				if (AssetInvBases.IsValidIndex(b))
				{
					Sk.RefBasesInv[b] = AssetInvBases[b];
				}
				else
				{
					Sk.RefBasesInv[b] = FMatrix44f(Sk.RefCS[b].ToMatrixWithScale()).Inverse();
				}

				Sk.Regions[b] = ClassifyBoneRegionByName(Sk.BoneNames[b]);
			}

			// Propagate region labels downward onto unnamed corrective/twist children of known limb bones.
			for (int32 b = 0; b < NumBones; ++b)
			{
				if (Sk.Regions[b] == EBodyRegion::Unknown)
				{
					const int32 P = Sk.ParentIndices[b];
					if (P != INDEX_NONE && Sk.Regions[P] != EBodyRegion::Root && Sk.Regions[P] != EBodyRegion::Unknown)
					{
						Sk.Regions[b] = Sk.Regions[P];
					}
				}
			}

			// Pre-classify helper/corrective/twist/virtual bones before building limb segments so UE5 Manny/MetaHuman
			// limb bones with 4-8 twist/corrective children never have their segment length collapsed by child averaging!
			for (int32 b = 0; b < NumBones; ++b)
			{
				const bool bIsVirtualBone = (b >= Sk.NumRawBones);
				Sk.bIsHelperOrCorrective[b] = bIsVirtualBone || (Sk.Regions[b] == EBodyRegion::Root) || IsHelperOrCorrectiveBoneName(Sk.BoneNames[b]);
			}

			auto IsLimbChainRegion = [](EBodyRegion R)
			{
				return R == EBodyRegion::LeftClavicle || R == EBodyRegion::RightClavicle ||
					R == EBodyRegion::LeftUpperArm || R == EBodyRegion::RightUpperArm ||
					R == EBodyRegion::LeftLowerArmHand || R == EBodyRegion::RightLowerArmHand ||
					R == EBodyRegion::LeftLeg || R == EBodyRegion::RightLeg;
			};

			// Build bind-pose 3D bone segments (Head -> Tail) for spatial proximity checks.
			for (int32 b = 0; b < NumBones; ++b)
			{
				const FVector3f Head = FVector3f(Sk.RefCS[b].GetLocation());
				Sk.SegHead[b] = Head;
				Sk.SegTail[b] = Head;

				FVector3f SumStructChild = FVector3f::ZeroVector;
				int32 StructChildCount = 0;
				float BestStructDist = 0.0f;
				FVector3f BestStructPos = Head;

				FVector3f SumAnyChild = FVector3f::ZeroVector;
				int32 AnyChildCount = 0;
				float BestAnyDist = 0.0f;
				FVector3f BestAnyPos = Head;

				for (int32 c : Children[b])
				{
					const FVector3f CPos = FVector3f(Sk.RefCS[c].GetLocation());
					const float Dist = FVector3f::Distance(Head, CPos);
					if (Dist > 1.0f)
					{
						SumAnyChild += CPos;
						++AnyChildCount;
						if (Dist > BestAnyDist)
						{
							BestAnyDist = Dist;
							BestAnyPos = CPos;
						}
						if (!Sk.bIsHelperOrCorrective[c])
						{
							SumStructChild += CPos;
							++StructChildCount;
							if (Dist > BestStructDist)
							{
								BestStructDist = Dist;
								BestStructPos = CPos;
							}
						}
					}
				}

				const bool bIsLimb = IsLimbChainRegion(Sk.Regions[b]);
				if (StructChildCount == 1)
				{
					Sk.SegTail[b] = BestStructPos;
				}
				else if (StructChildCount > 1)
				{
					// On limb bones, follow the furthest structural next-joint child (e.g. upperarm -> lowerarm, hand -> middle finger);
					// on torso/branching joints, average structural children.
					Sk.SegTail[b] = bIsLimb ? BestStructPos : (SumStructChild / static_cast<float>(StructChildCount));
				}
				else if (AnyChildCount > 0)
				{
					Sk.SegTail[b] = bIsLimb ? BestAnyPos : (SumAnyChild / static_cast<float>(AnyChildCount));
				}
				else if (Sk.ParentIndices[b] != INDEX_NONE)
				{
					// Leaf bone (e.g. hand/foot/head): short forward extension scaled from parent bone length.
					const int32 P = Sk.ParentIndices[b];
					const FVector3f ParentPos = FVector3f(Sk.RefCS[P].GetLocation());
					const FVector3f Dir = (Head - ParentPos);
					const float ParentLen = Dir.Size();
					if (ParentLen > 1.0f)
					{
						Sk.SegTail[b] = Head + (Dir / ParentLen) * FMath::Min(ParentLen * 0.45f, 12.0f);
					}
				}
				Sk.SegLenCm[b] = FVector3f::Distance(Sk.SegHead[b], Sk.SegTail[b]);
				Sk.bIsStructuralSegment[b] = (!Sk.bIsHelperOrCorrective[b] && Sk.SegLenCm[b] >= 2.0f);
			}

			// Locate canonical primary limb roots (preferring shallowest non-virtual, non-helper/twist/IK raw bone in each region).
			auto PickPrimaryBone = [&Sk](TFunctionRef<bool(int32, const FString&, const TArray<FString>&)> Pred) -> int32
			{
				int32 BestIdx = INDEX_NONE;
				int32 BestDepth = MAX_int32;
				for (int32 b = 0; b < Sk.NumRawBones; ++b)
				{
					if (Sk.bIsHelperOrCorrective[b])
					{
						continue;
					}
					const FString Low = Sk.BoneNames[b].ToString().ToLower();
					const TArray<FString> Toks = TokenizeBoneName(Sk.BoneNames[b]);
					if (Pred(b, Low, Toks))
					{
						if (Sk.Depths[b] < BestDepth)
						{
							BestDepth = Sk.Depths[b];
							BestIdx = b;
						}
					}
				}
				return BestIdx;
			};

			Sk.PelvisIdx = PickPrimaryBone([](int32, const FString& L, const TArray<FString>& T) {
				return HasAnyToken(T, { TEXT("pelvis"), TEXT("hips") }) || L == TEXT("pelvis") || L == TEXT("hips");
			});
			// SpineTop: highest-depth non-virtual, non-helper spine/chest/neck/head bone.
			int32 BestSpineDepth = -1;
			for (int32 b = 0; b < Sk.NumRawBones; ++b)
			{
				if (Sk.bIsHelperOrCorrective[b])
				{
					continue;
				}
				const FString L = Sk.BoneNames[b].ToString().ToLower();
				if (L.Contains(TEXT("spine")) || L.Contains(TEXT("chest")) || L == TEXT("neck_01") || L == TEXT("neck") || L == TEXT("head"))
				{
					if (Sk.Depths[b] > BestSpineDepth)
					{
						BestSpineDepth = Sk.Depths[b];
						Sk.SpineTopIdx = b;
					}
				}
			}

			Sk.ClavicleLIdx = PickPrimaryBone([&Sk](int32 b, const FString& L, const TArray<FString>& T) {
				return Sk.Regions[b] == EBodyRegion::LeftClavicle && (HasAnyToken(T, { TEXT("clavicle"), TEXT("collar"), TEXT("shoulder") }) || L.Contains(TEXT("clavicle")));
			});
			Sk.ClavicleRIdx = PickPrimaryBone([&Sk](int32 b, const FString& L, const TArray<FString>& T) {
				return Sk.Regions[b] == EBodyRegion::RightClavicle && (HasAnyToken(T, { TEXT("clavicle"), TEXT("collar"), TEXT("shoulder") }) || L.Contains(TEXT("clavicle")));
			});
			Sk.UpperArmLIdx = PickPrimaryBone([&Sk](int32 b, const FString&, const TArray<FString>&) {
				return Sk.Regions[b] == EBodyRegion::LeftUpperArm;
			});
			Sk.UpperArmRIdx = PickPrimaryBone([&Sk](int32 b, const FString&, const TArray<FString>&) {
				return Sk.Regions[b] == EBodyRegion::RightUpperArm;
			});
			Sk.LowerArmLIdx = PickPrimaryBone([&Sk](int32 b, const FString& L, const TArray<FString>& T) {
				return Sk.Regions[b] == EBodyRegion::LeftLowerArmHand && IsLowerArmBoneName(L, T);
			});
			Sk.LowerArmRIdx = PickPrimaryBone([&Sk](int32 b, const FString& L, const TArray<FString>& T) {
				return Sk.Regions[b] == EBodyRegion::RightLowerArmHand && IsLowerArmBoneName(L, T);
			});
			Sk.ThighLIdx = PickPrimaryBone([&Sk](int32 b, const FString& L, const TArray<FString>& T) {
				return Sk.Regions[b] == EBodyRegion::LeftLeg && IsUpperLegBoneName(L, T);
			});
			Sk.ThighRIdx = PickPrimaryBone([&Sk](int32 b, const FString& L, const TArray<FString>& T) {
				return Sk.Regions[b] == EBodyRegion::RightLeg && IsUpperLegBoneName(L, T);
			});
			Sk.CalfLIdx = PickPrimaryBone([&Sk](int32 b, const FString& L, const TArray<FString>& T) {
				return Sk.Regions[b] == EBodyRegion::LeftLeg && IsLowerLegBoneName(L, T);
			});
			Sk.CalfRIdx = PickPrimaryBone([&Sk](int32 b, const FString& L, const TArray<FString>& T) {
				return Sk.Regions[b] == EBodyRegion::RightLeg && IsLowerLegBoneName(L, T);
			});

			// Derive CharUp, CharLeft, CharFwd directly from bind-pose skeleton landmarks (zero hardcoded world axes).
			if (Sk.PelvisIdx != INDEX_NONE && Sk.SpineTopIdx != INDEX_NONE)
			{
				const FVector UpVec = Sk.RefCS[Sk.SpineTopIdx].GetLocation() - Sk.RefCS[Sk.PelvisIdx].GetLocation();
				if (UpVec.SizeSquared() > 1.0)
				{
					Sk.CharUp = UpVec.GetSafeNormal();
				}
			}
			FVector RawLeft = FVector::ZeroVector;
			if (Sk.UpperArmLIdx != INDEX_NONE && Sk.UpperArmRIdx != INDEX_NONE)
			{
				RawLeft = Sk.RefCS[Sk.UpperArmLIdx].GetLocation() - Sk.RefCS[Sk.UpperArmRIdx].GetLocation();
			}
			else if (Sk.ThighLIdx != INDEX_NONE && Sk.ThighRIdx != INDEX_NONE)
			{
				RawLeft = Sk.RefCS[Sk.ThighLIdx].GetLocation() - Sk.RefCS[Sk.ThighRIdx].GetLocation();
			}
			RawLeft -= Sk.CharUp * FVector::DotProduct(RawLeft, Sk.CharUp);
			if (RawLeft.SizeSquared() > 1.0)
			{
				Sk.CharLeft = RawLeft.GetSafeNormal();
				// In UE's left-handed coordinate frame (+X left, +Y anterior, +Z up), Up ^ Left == +Y (anterior chest).
				Sk.CharFwd = FVector::CrossProduct(Sk.CharUp, Sk.CharLeft).GetSafeNormal();
			}
			else
			{
				FVector T1, T2;
				Sk.CharUp.FindBestAxisVectors(T1, T2);
				Sk.CharLeft = T1;
				Sk.CharFwd = FVector::CrossProduct(Sk.CharUp, Sk.CharLeft).GetSafeNormal();
			}

			// Estimate character height from bind-pose bone bounds along CharUp.
			double MinUp = DBL_MAX;
			double MaxUp = -DBL_MAX;
			for (int32 b = 0; b < NumBones; ++b)
			{
				const double Proj = FVector::DotProduct(Sk.RefCS[b].GetLocation(), Sk.CharUp);
				MinUp = FMath::Min(MinUp, Proj);
				MaxUp = FMath::Max(MaxUp, Proj);
			}
			if (MaxUp > MinUp + 1.0)
			{
				Sk.CharacterHeightCm = static_cast<float>(MaxUp - MinUp);
			}

			return Sk;
		}

		// True when BoneA and BoneB belong to kinematically incompatible regions that should NOT share weight
		// (or represent a spatial host mismatch). Adjacent bridge joints (Torso<->Clavicle, Clavicle<->UpperArm,
		// UpperArm<->LowerArm, Pelvis<->Thigh, Spine<->HeadNeck) explicitly return false for zero false positives.
		static bool AreRegionsKinematicallyDisjoint(
			const FSkeletonAnalysis& Sk,
			int32 BoneA,
			int32 BoneB,
			const FVector3f& VertexPosRest)
		{
			if (BoneA == BoneB || !Sk.Regions.IsValidIndex(BoneA) || !Sk.Regions.IsValidIndex(BoneB))
			{
				return false;
			}
			const EBodyRegion RA = Sk.Regions[BoneA];
			const EBodyRegion RB = Sk.Regions[BoneB];

			// Ignore root bone helper blends when either side is Root (handled separately if isolated).
			if (RA == EBodyRegion::Root || RB == EBodyRegion::Root)
			{
				return false;
			}

			// 1. Semantic humanoid cross-region rules when both regions are known.
			if (RA != EBodyRegion::Unknown && RB != EBodyRegion::Unknown)
			{
				if (RA == RB)
				{
					return false;
				}
				auto IsPair = [RA, RB](EBodyRegion X, EBodyRegion Y)
				{
					return (RA == X && RB == Y) || (RA == Y && RB == X);
				};
				auto IsLeftArm = [](EBodyRegion R) { return R == EBodyRegion::LeftUpperArm || R == EBodyRegion::LeftLowerArmHand; };
				auto IsRightArm = [](EBodyRegion R) { return R == EBodyRegion::RightUpperArm || R == EBodyRegion::RightLowerArmHand; };

				// Opposite limbs NEVER legitimately share weights (left/right arm, left/right leg below crotch, arm/leg).
				if ((IsLeftArm(RA) && IsRightArm(RB)) || (IsRightArm(RA) && IsLeftArm(RB)))
				{
					return true;
				}
				if (IsPair(EBodyRegion::LeftLeg, EBodyRegion::RightLeg))
				{
					// Allow a small blend band right at the pubic/crotch seam (< 22% of thigh length below hip joint),
					// but flag all L<->R cross-leg bleed along the thighs, knees, calves, and skirts below the crotch.
					if (Sk.ThighLIdx != INDEX_NONE && Sk.ThighRIdx != INDEX_NONE)
					{
						const float HipUp = 0.5f * static_cast<float>(
							FVector::DotProduct(Sk.RefCS[Sk.ThighLIdx].GetLocation(), Sk.CharUp) +
							FVector::DotProduct(Sk.RefCS[Sk.ThighRIdx].GetLocation(), Sk.CharUp));
						const float VertUp = static_cast<float>(FVector::DotProduct(FVector(VertexPosRest), Sk.CharUp));
						const float ThighLen = FMath::Max(Sk.SegLenCm[Sk.ThighLIdx], Sk.SegLenCm[Sk.ThighRIdx]);
						const float CrotchBandCm = (ThighLen > 5.0f) ? (ThighLen * 0.22f) : (Sk.CharacterHeightCm * 0.05f);
						if ((HipUp - VertUp) <= CrotchBandCm)
						{
							return false;
						}
					}
					return true;
				}
				// Any arm or shoulder/clavicle <-> any leg is always disjoint (classic A-pose wrist/shoulder-to-thigh/hip leak!).
				auto IsArmOrClavicle = [](EBodyRegion R)
				{
					return R == EBodyRegion::LeftClavicle || R == EBodyRegion::RightClavicle ||
						R == EBodyRegion::LeftUpperArm || R == EBodyRegion::RightUpperArm ||
						R == EBodyRegion::LeftLowerArmHand || R == EBodyRegion::RightLowerArmHand;
				};
				if ((IsArmOrClavicle(RA) && (RB == EBodyRegion::LeftLeg || RB == EBodyRegion::RightLeg)) ||
					(IsArmOrClavicle(RB) && (RA == EBodyRegion::LeftLeg || RA == EBodyRegion::RightLeg)))
				{
					return true;
				}
				// LowerArm/Hand <-> TorsoSpine / Clavicle / HeadNeck is ALWAYS disjoint (never valid for forearm/cuff to carry spine/pelvis!).
				if (((RA == EBodyRegion::LeftLowerArmHand || RA == EBodyRegion::RightLowerArmHand) &&
					 (RB == EBodyRegion::TorsoSpine || RB == EBodyRegion::LeftClavicle || RB == EBodyRegion::RightClavicle || RB == EBodyRegion::HeadNeck)) ||
					((RB == EBodyRegion::LeftLowerArmHand || RB == EBodyRegion::RightLowerArmHand) &&
					 (RA == EBodyRegion::TorsoSpine || RA == EBodyRegion::LeftClavicle || RA == EBodyRegion::RightClavicle || RA == EBodyRegion::HeadNeck)))
				{
					return true;
				}
				// UpperArm <-> opposite Clavicle or HeadNeck is always disjoint.
				if (IsPair(EBodyRegion::LeftUpperArm, EBodyRegion::RightClavicle) ||
					IsPair(EBodyRegion::RightUpperArm, EBodyRegion::LeftClavicle) ||
					IsPair(EBodyRegion::LeftUpperArm, EBodyRegion::HeadNeck) ||
					IsPair(EBodyRegion::RightUpperArm, EBodyRegion::HeadNeck))
				{
					return true;
				}

				auto IsLowerTorsoBone = [&Sk](int32 BoneIdx, int32 PrimaryArmIdx) -> bool
				{
					const FString L = Sk.BoneNames[BoneIdx].ToString().ToLower();
					const TArray<FString> T = TokenizeBoneName(Sk.BoneNames[BoneIdx]);
					if (HasAnyToken(T, { TEXT("pelvis"), TEXT("hips"), TEXT("hip"), TEXT("glute"), TEXT("butt"), TEXT("waist"), TEXT("belly"), TEXT("abdom") }))
					{
						return true;
					}
					// Use skeleton topology rather than assuming 5-spine numbering: on 2-spine / Unity Humanoid rigs,
					// spine_02/Spine2 is the upper chest (TreeDist <= 3 to PrimaryArm), whereas on 5-spine UE5 Manny/MetaHuman
					// spine_01/spine_02 have TreeDist 5..6 to upperarm and remain flagged as lower torso.
					if (PrimaryArmIdx != INDEX_NONE && Sk.GetTreeDistance(BoneIdx, PrimaryArmIdx) <= 3)
					{
						return false;
					}
					return L == TEXT("spine_01") || L == TEXT("spine_02") || L == TEXT("spine1") || L == TEXT("spine2") || L == TEXT("spine") ||
						(Sk.PelvisIdx != INDEX_NONE && Sk.GetTreeDistance(BoneIdx, Sk.PelvisIdx) <= 1);
				};

				// UpperArm <-> TorsoSpine: legitimate right at the shoulder/armpit seam with upper-chest/latissimus/pec bones
				// (supporting 5-spine UE5 Manny/MetaHuman TreeDist <= 5 within proximal 35% of primary upperarm),
				// but ALWAYS a leak with lower torso/pelvis OR on mid-to-distal bicep!
				if (IsPair(EBodyRegion::LeftUpperArm, EBodyRegion::TorsoSpine) ||
					IsPair(EBodyRegion::RightUpperArm, EBodyRegion::TorsoSpine))
				{
					const int32 TorsoBone = (RA == EBodyRegion::TorsoSpine) ? BoneA : BoneB;
					const int32 ArmBone = (TorsoBone == BoneA) ? BoneB : BoneA;
					// Measure along the primary UpperArm segment when ArmBone is a twist/corrective child.
					const int32 PrimaryArm = (Sk.Regions[ArmBone] == EBodyRegion::LeftUpperArm && Sk.UpperArmLIdx != INDEX_NONE)
						? Sk.UpperArmLIdx
						: ((Sk.Regions[ArmBone] == EBodyRegion::RightUpperArm && Sk.UpperArmRIdx != INDEX_NONE) ? Sk.UpperArmRIdx : ArmBone);
					if (IsLowerTorsoBone(TorsoBone, PrimaryArm))
					{
						return true;
					}
					const int32 TreeDist = Sk.GetTreeDistance(BoneA, BoneB);
					if (TreeDist >= 6)
					{
						return true;
					}
					const float ArmLen = Sk.SegLenCm[PrimaryArm];
					if (ArmLen > 2.0f)
					{
						const FVector3f ArmDir = (Sk.SegTail[PrimaryArm] - Sk.SegHead[PrimaryArm]) / ArmLen;
						const float AlongArm = FVector3f::DotProduct(VertexPosRest - Sk.SegHead[PrimaryArm], ArmDir);
						if (AlongArm > ArmLen * 0.35f)
						{
							return true;
						}
					}
					return false;
				}
				// TorsoSpine <-> LeftLeg/RightLeg: pelvis / direct-pelvis-child spine (covers spine_01, mixamorig:Spine, Bip01 Spine)
				// <-> thigh/hip-corrective at hip (TreeDist <= 3) is adjacent; upper-chest/pec/spine_02+ <-> leg OR pelvis <-> calf/foot is disjoint.
				if (IsPair(EBodyRegion::TorsoSpine, EBodyRegion::LeftLeg) ||
					IsPair(EBodyRegion::TorsoSpine, EBodyRegion::RightLeg))
				{
					const int32 TorsoBone = (RA == EBodyRegion::TorsoSpine) ? BoneA : BoneB;
					const int32 LegBone = (TorsoBone == BoneA) ? BoneB : BoneA;
					const FString TorsoLow = Sk.BoneNames[TorsoBone].ToString().ToLower();
					const TArray<FString> TorsoToks = TokenizeBoneName(Sk.BoneNames[TorsoBone]);
					const bool bIsHipBridgeTorso = HasAnyToken(TorsoToks, { TEXT("pelvis"), TEXT("hips"), TEXT("hip"), TEXT("glute"), TEXT("butt") }) ||
						(Sk.PelvisIdx != INDEX_NONE && Sk.GetTreeDistance(TorsoBone, Sk.PelvisIdx) <= 1) ||
						TorsoLow == TEXT("spine_01") || TorsoLow == TEXT("spine1") || TorsoLow == TEXT("spine");
					if (!bIsHipBridgeTorso)
					{
						return true;
					}
					const FString LegLow = Sk.BoneNames[LegBone].ToString().ToLower();
					const TArray<FString> LegToks = TokenizeBoneName(Sk.BoneNames[LegBone]);
					const bool bIsThighBone = IsUpperLegBoneName(LegLow, LegToks);
					if (!bIsThighBone)
					{
						return true;
					}
					return Sk.GetTreeDistance(BoneA, BoneB) >= 4;
				}
				// HeadNeck <-> Leg / Clavicle-opposite-arm already handled; HeadNeck <-> Leg is always disjoint.
				if (IsPair(EBodyRegion::HeadNeck, EBodyRegion::LeftLeg) ||
					IsPair(EBodyRegion::HeadNeck, EBodyRegion::RightLeg))
				{
					return true;
				}
				return false;
			}

			// 2. Generic kinematic-tree fallback for non-humanoid / custom-named skeletons (creatures, mechs, tentacles).
			int32 DepthA = 0;
			int32 DepthB = 0;
			const int32 TreeDist = Sk.GetTreeDistance(BoneA, BoneB, &DepthA, &DepthB);
			return (TreeDist >= 4) && (DepthA >= 2) && (DepthB >= 2);
		}

		static float PointToSegmentDistSq(const FVector3f& P, const FVector3f& A, const FVector3f& B, float* OutT = nullptr)
		{
			const FVector3f AB = B - A;
			const float LenSq = AB.SizeSquared();
			if (LenSq <= 1.0e-6f)
			{
				if (OutT) *OutT = 0.0f;
				return FVector3f::DistSquared(P, A);
			}
			const float T = FMath::Clamp(FVector3f::DotProduct(P - A, AB) / LenSq, 0.0f, 1.0f);
			if (OutT) *OutT = T;
			const FVector3f Closest = A + AB * T;
			return FVector3f::DistSquared(P, Closest);
		}

		// Extracts LOD RestPositions, Indices, and exact per-vertex skin weights (RenderData primary, FMeshDescription fallback for -NullRHI).
		static FExtractedSkinMesh ExtractSkinMeshData(
			USkinnedAsset* SkinnedAsset,
			USkinnedMeshComponent* OptionalComp,
			int32 RequestedLod)
		{
			FExtractedSkinMesh Out;
			if (!SkinnedAsset)
			{
				return Out;
			}

			const int32 NumBones = SkinnedAsset->GetRefSkeleton().GetNum();
			const FSkeletalMeshRenderData* RenderData = SkinnedAsset->GetResourceForRendering();
			if (RenderData && RenderData->LODRenderData.Num() > 0)
			{
				const int32 SafeLod = FMath::Clamp(RequestedLod, 0, RenderData->LODRenderData.Num() - 1);
				const FSkeletalMeshLODRenderData& LODData = RenderData->LODRenderData[SafeLod];
				const FPositionVertexBuffer& PosVB = LODData.StaticVertexBuffers.PositionVertexBuffer;
				const uint32 NumVerts = PosVB.GetNumVertices();
				const FSkinWeightVertexBuffer* SW = OptionalComp ? OptionalComp->GetSkinWeightBuffer(SafeLod) : &LODData.SkinWeightVertexBuffer;

				const bool bPosOk = (!FPlatformProperties::RequiresCookedData() || IsRunningCommandlet() || PosVB.GetAllowCPUAccess()) &&
					PosVB.GetVertexData() != nullptr && NumVerts > 0;
				const bool bIdxOk = IsMultiSizeIndexContainerCPUAccessible(LODData.MultiSizeIndexContainer);
				const bool bSwOk = SW && IsSkinWeightsCPUAccessible(SW, NumVerts);

				if (bPosOk && bIdxOk && bSwOk)
				{
					TArray<bool> ValidMask;
					ValidMask.Init(false, static_cast<int32>(NumVerts));
					TArray<int32> VertToSection;
					VertToSection.Init(INDEX_NONE, static_cast<int32>(NumVerts));
					for (int32 s = 0; s < LODData.RenderSections.Num(); ++s)
					{
						const FSkelMeshRenderSection& Sec = LODData.RenderSections[s];
						if (Sec.bDisabled)
						{
							continue;
						}
						const int32 EndV = FMath::Min<int32>(static_cast<int32>(Sec.BaseVertexIndex + Sec.NumVertices), static_cast<int32>(NumVerts));
						for (int32 vi = static_cast<int32>(Sec.BaseVertexIndex); vi < EndV; ++vi)
						{
							ValidMask[vi] = true;
							VertToSection[vi] = s;
						}
					}

					const FSkinWeightDataVertexBuffer* DataVB = SW->GetDataVertexBuffer();
					TArray<TArray<FBoneInfluence, TInlineAllocator<8>>> TempInf;
					TArray<float> TempSums;
					TempInf.SetNum(static_cast<int32>(NumVerts));
					TempSums.SetNumZeroed(static_cast<int32>(NumVerts));
					int32 PositiveSkinVertCount = 0;
					int32 MaxObsInf = 0;

					for (uint32 v = 0; v < NumVerts; ++v)
					{
						if (!ValidMask[v])
						{
							continue;
						}
						const int32 SecIdx = VertToSection[v];
						if (!LODData.RenderSections.IsValidIndex(SecIdx))
						{
							continue;
						}
						const FSkelMeshRenderSection& Sec = LODData.RenderSections[SecIdx];
						uint32 VertWeightOffset = 0;
						uint32 VertInfCount = 0;
						SW->GetVertexInfluenceOffsetCount(v, VertWeightOffset, VertInfCount);
						float SumW = 0.0f;
						for (uint32 inf = 0; inf < VertInfCount; ++inf)
						{
							const uint16 RawW = DataVB
								? DataVB->GetBoneWeight(VertWeightOffset, VertInfCount, inf)
								: SW->GetBoneWeight(v, inf);
							if (RawW == 0)
							{
								continue;
							}
							const float W = static_cast<float>(RawW) / 65535.0f;
							const uint32 SecBoneIdx = DataVB
								? DataVB->GetBoneIndex(VertWeightOffset, VertInfCount, inf)
								: SW->GetBoneIndex(v, inf);
							if (Sec.BoneMap.IsValidIndex(static_cast<int32>(SecBoneIdx)))
							{
								const int32 RefBoneIdx = static_cast<int32>(Sec.BoneMap[SecBoneIdx]);
								if (RefBoneIdx >= 0 && RefBoneIdx < NumBones)
								{
									SumW += W;
									// Merge duplicate bone entries if present.
									bool bMerged = false;
									for (FBoneInfluence& Existing : TempInf[v])
									{
										if (Existing.BoneIndex == RefBoneIdx)
										{
											Existing.Weight += W;
											bMerged = true;
											break;
										}
									}
									if (!bMerged)
									{
										TempInf[v].Add({ RefBoneIdx, W });
									}
								}
							}
						}
						TempSums[v] = SumW;
						if (SumW > 1.0e-4f)
						{
							++PositiveSkinVertCount;
							MaxObsInf = FMath::Max(MaxObsInf, TempInf[v].Num());
							TempInf[v].Sort([](const FBoneInfluence& A, const FBoneInfluence& B) { return A.Weight > B.Weight; });
						}
					}

					// Under -NullRHI, FSkinWeightVertexBuffer can report NumVertices > 0 with all-zero weights;
					// only check HasMeshDescription(SafeLod) when PositiveSkinVertCount == 0 so healthy RenderData
					// assets never deserialize FMeshDescription bulk data from disk.
					bool bHasEditorDescFallback = false;
#if WITH_EDITOR
					if (PositiveSkinVertCount == 0)
					{
						if (const USkeletalMesh* SkelMesh = Cast<USkeletalMesh>(SkinnedAsset))
						{
							bHasEditorDescFallback = SkelMesh->IsValidLODIndex(SafeLod) && SkelMesh->HasMeshDescription(SafeLod);
						}
					}
#endif
					if (PositiveSkinVertCount > 0 || !bHasEditorDescFallback)
					{
						Out.ActiveLOD = SafeLod;
						Out.bVerticesInRenderOrder = true;
						Out.RestPositions.SetNumUninitialized(static_cast<int32>(NumVerts));
						Out.RestVertexNormals.SetNumZeroed(static_cast<int32>(NumVerts));
						const FStaticMeshVertexBuffer& SMVB = LODData.StaticVertexBuffers.StaticMeshVertexBuffer;
						const bool bHasTangents = IsStaticMeshTangentsCPUAccessible(SMVB, NumVerts);
						for (uint32 v = 0; v < NumVerts; ++v)
						{
							Out.RestPositions[v] = PosVB.VertexPosition(v);
							// Leave missing tangents as ZeroVector (never (0,0,1)) so downward-facing triangles aren't false-flagged as inverted!
							Out.RestVertexNormals[v] = bHasTangents ? FVector3f(SMVB.VertexTangentZ(v)).GetSafeNormal() : FVector3f::ZeroVector;
						}

						const FRawStaticIndexBuffer16or32Interface* IB = LODData.MultiSizeIndexContainer.GetIndexBuffer();
						for (int32 s = 0; s < LODData.RenderSections.Num(); ++s)
						{
							const FSkelMeshRenderSection& Sec = LODData.RenderSections[s];
							if (Sec.bDisabled || Sec.NumTriangles == 0)
							{
								continue;
							}
							const uint32 StartIdx = Sec.BaseIndex;
							const uint32 EndIdx = StartIdx + Sec.NumTriangles * 3;
							if (IB && EndIdx <= static_cast<uint32>(IB->Num()))
							{
								for (uint32 idx = StartIdx; idx + 2 < EndIdx; idx += 3)
								{
									const uint32 I0 = IB->Get(idx);
									const uint32 I1 = IB->Get(idx + 1);
									const uint32 I2 = IB->Get(idx + 2);
									if (I0 < NumVerts && I1 < NumVerts && I2 < NumVerts && ValidMask[I0] && ValidMask[I1] && ValidMask[I2])
									{
										Out.Indices.Add(I0);
										Out.Indices.Add(I1);
										Out.Indices.Add(I2);
									}
								}
							}
						}

						Out.ValidVertexMask = MoveTemp(ValidMask);
						Out.Influences = MoveTemp(TempInf);
						Out.RawWeightSums = MoveTemp(TempSums);
						Out.MaxInfluencesObserved = MaxObsInf;
						Out.bValid = (Out.RestPositions.Num() > 0 && Out.Indices.Num() >= 3);
						return Out;
					}
				}
			}

#if WITH_EDITOR
			// Fallback: extract directly from FMeshDescription (authoritative source mesh under -NullRHI).
			if (USkeletalMesh* SkelMesh = Cast<USkeletalMesh>(SkinnedAsset))
			{
				const int32 NumLods = SkelMesh->GetLODNum();
				if (NumLods > 0)
				{
					const int32 SafeLod = FMath::Clamp(RequestedLod, 0, NumLods - 1);
					if (const FMeshDescription* MD = SkelMesh->GetMeshDescription(SafeLod))
					{
						FSkeletalMeshConstAttributes Attrs(*MD);
						const TVertexAttributesConstRef<FVector3f> VPos = MD->GetVertexPositions();
						const FSkinWeightsVertexAttributesConstRef VSW = Attrs.GetVertexSkinWeights();
						const TVertexInstanceAttributesConstRef<FVector3f> INorm = Attrs.GetVertexInstanceNormals();

						TMap<FVertexID, int32> VidToLocal;
						VidToLocal.Reserve(MD->Vertices().Num());
						for (const FVertexID VID : MD->Vertices().GetElementIDs())
						{
							const int32 Idx = Out.RestPositions.Add(VPos[VID]);
							VidToLocal.Add(VID, Idx);
							Out.RestVertexNormals.Add(FVector3f::ZeroVector);
							Out.ValidVertexMask.Add(true);
							Out.Influences.AddDefaulted();
							Out.RawWeightSums.Add(0.0f);

							if (VSW.IsValid())
							{
								const FVertexBoneWeightsConst BW = VSW.Get(VID);
								float SumW = 0.0f;
								for (const UE::AnimationCore::FBoneWeight& Entry : BW)
								{
									const float W = Entry.GetWeight();
									const int32 BIdx = Entry.GetBoneIndex();
									if (W > 0.0f && BIdx >= 0 && BIdx < NumBones)
									{
										SumW += W;
										Out.Influences[Idx].Add({ BIdx, W });
									}
								}
								Out.RawWeightSums[Idx] = SumW;
								Out.MaxInfluencesObserved = FMath::Max(Out.MaxInfluencesObserved, Out.Influences[Idx].Num());
								Out.Influences[Idx].Sort([](const FBoneInfluence& A, const FBoneInfluence& B) { return A.Weight > B.Weight; });
							}
						}

						for (const FTriangleID TID : MD->Triangles().GetElementIDs())
						{
							const TArrayView<const FVertexInstanceID> TriInsts = MD->GetTriangleVertexInstances(TID);
							if (TriInsts.Num() != 3)
							{
								continue;
							}
							const int32* I0 = VidToLocal.Find(MD->GetVertexInstanceVertex(TriInsts[0]));
							const int32* I1 = VidToLocal.Find(MD->GetVertexInstanceVertex(TriInsts[1]));
							const int32* I2 = VidToLocal.Find(MD->GetVertexInstanceVertex(TriInsts[2]));
							if (I0 && I1 && I2)
							{
								Out.Indices.Add(static_cast<uint32>(*I0));
								Out.Indices.Add(static_cast<uint32>(*I1));
								Out.Indices.Add(static_cast<uint32>(*I2));
								if (INorm.IsValid())
								{
									const FVector3f TriN = (INorm[TriInsts[0]] + INorm[TriInsts[1]] + INorm[TriInsts[2]]).GetSafeNormal();
									Out.RestTriAuthoredNormals.Add(TriN);
									Out.RestVertexNormals[*I0] += INorm[TriInsts[0]];
									Out.RestVertexNormals[*I1] += INorm[TriInsts[1]];
									Out.RestVertexNormals[*I2] += INorm[TriInsts[2]];
								}
								else
								{
									Out.RestTriAuthoredNormals.Add(FVector3f::ZeroVector);
								}
							}
						}
						for (FVector3f& N : Out.RestVertexNormals)
						{
							// Leave missing or opposing-face-canceled normals as ZeroVector (never (0,0,1))!
							N = N.IsNearlyZero() ? FVector3f::ZeroVector : N.GetSafeNormal();
						}

						Out.ActiveLOD = SafeLod;
						Out.bVerticesInRenderOrder = false;
						Out.bValid = (Out.RestPositions.Num() > 0 && Out.Indices.Num() >= 3);
						return Out;
					}
				}
			}
#endif // WITH_EDITOR

			return Out;
		}

		// 27-neighbor distance-verified spatial hash welding so UV/sewing seam copies never split dihedral edges.
		static void BuildCanonicalWeldedVertexIds(
			const TArray<FVector3f>& RestPositions,
			const TArray<bool>& ValidMask,
			TArray<int32>& OutVertToCanon)
		{
			const int32 NumVerts = RestPositions.Num();
			OutVertToCanon.Init(INDEX_NONE, NumVerts);
			const float CellSize = kWeldTolCm;
			const float InvCell = 1.0f / CellSize;
			const float TolSq = kWeldTolCm * kWeldTolCm;

			TMap<FIntVector, TArray<int32, TInlineAllocator<4>>> Grid;
			Grid.Reserve(NumVerts);
			TArray<FVector3f> CanonPos;
			CanonPos.Reserve(NumVerts);

			for (int32 v = 0; v < NumVerts; ++v)
			{
				if (!ValidMask.IsValidIndex(v) || !ValidMask[v])
				{
					continue;
				}
				const FVector3f& P = RestPositions[v];
				if (!P.ContainsNaN() && P.GetAbsMax() < kMaxReasonableCoordCm)
				{
					const FIntVector Cell(
						FMath::FloorToInt(P.X * InvCell),
						FMath::FloorToInt(P.Y * InvCell),
						FMath::FloorToInt(P.Z * InvCell));

					int32 FoundCanon = INDEX_NONE;
					for (int32 dx = -1; dx <= 1 && FoundCanon == INDEX_NONE; ++dx)
					{
						for (int32 dy = -1; dy <= 1 && FoundCanon == INDEX_NONE; ++dy)
						{
							for (int32 dz = -1; dz <= 1 && FoundCanon == INDEX_NONE; ++dz)
							{
								if (const TArray<int32, TInlineAllocator<4>>* Bucket = Grid.Find(Cell + FIntVector(dx, dy, dz)))
								{
									for (int32 Cand : *Bucket)
									{
										if (FVector3f::DistSquared(P, CanonPos[Cand]) <= TolSq)
										{
											FoundCanon = Cand;
											break;
										}
									}
								}
							}
						}
					}
					if (FoundCanon == INDEX_NONE)
					{
						FoundCanon = CanonPos.Add(P);
						Grid.FindOrAdd(Cell).Add(FoundCanon);
					}
					OutVertToCanon[v] = FoundCanon;
				}
			}
		}

		// Builds a pure-CPU LBS posed mesh from component-space bone transforms.
		static void ComputeCpuLbsPose(
			const FExtractedSkinMesh& Mesh,
			const TArray<FMatrix44f>& RefToLocals,
			TArray<FVector3f>& OutPositions,
			TArray<FMatrix44f>* OutPerVertBlendedRot = nullptr)
		{
			const int32 NumVerts = Mesh.RestPositions.Num();
			OutPositions.SetNumUninitialized(NumVerts);
			if (OutPerVertBlendedRot)
			{
				OutPerVertBlendedRot->SetNumUninitialized(NumVerts);
			}

			for (int32 v = 0; v < NumVerts; ++v)
			{
				if (!Mesh.ValidVertexMask[v] || Mesh.Influences[v].Num() == 0)
				{
					OutPositions[v] = Mesh.RestPositions[v];
					if (OutPerVertBlendedRot)
					{
						(*OutPerVertBlendedRot)[v] = FMatrix44f::Identity;
					}
					continue;
				}

				FVector3f BlendedPos = FVector3f::ZeroVector;
				FMatrix44f BlendedMat(EForceInit::ForceInitToZero);
				float WeightSum = 0.0f;
				for (const FBoneInfluence& Inf : Mesh.Influences[v])
				{
					if (RefToLocals.IsValidIndex(Inf.BoneIndex) && Inf.Weight > 0.0f)
					{
						const FMatrix44f& M = RefToLocals[Inf.BoneIndex];
						BlendedPos += M.TransformPosition(Mesh.RestPositions[v]) * Inf.Weight;
						if (OutPerVertBlendedRot)
						{
							for (int32 r = 0; r < 4; ++r)
							{
								for (int32 c = 0; c < 4; ++c)
								{
									BlendedMat.M[r][c] += M.M[r][c] * Inf.Weight;
								}
							}
						}
						WeightSum += Inf.Weight;
					}
				}
				if (WeightSum > 1.0e-4f)
				{
					OutPositions[v] = BlendedPos;
					if (OutPerVertBlendedRot)
					{
						(*OutPerVertBlendedRot)[v] = BlendedMat;
					}
				}
				else
				{
					OutPositions[v] = Mesh.RestPositions[v];
					if (OutPerVertBlendedRot)
					{
						(*OutPerVertBlendedRot)[v] = FMatrix44f::Identity;
					}
				}
			}
		}

		// Rotates a single bone AND its entire subtree around the bone's bind-pose pivot in component space.
		static void RotateBoneSubtreeInCS(
			const FSkeletonAnalysis& Sk,
			TArray<FTransform>& InOutCS,
			int32 RootBoneIdx,
			const FQuat& DeltaWorldRot)
		{
			if (!InOutCS.IsValidIndex(RootBoneIdx))
			{
				return;
			}
			const FVector Pivot = InOutCS[RootBoneIdx].GetLocation();
			const FQuat NormQ = DeltaWorldRot.GetNormalized();

			TArray<bool> InSubtree;
			InSubtree.Init(false, Sk.NumBones);
			InSubtree[RootBoneIdx] = true;
			for (int32 b = RootBoneIdx + 1; b < Sk.NumBones; ++b)
			{
				const int32 P = Sk.ParentIndices[b];
				if (P != INDEX_NONE && InSubtree[P])
				{
					InSubtree[b] = true;
				}
			}

			for (int32 b = RootBoneIdx; b < Sk.NumBones; ++b)
			{
				if (!InSubtree[b])
				{
					continue;
				}
				const FVector Rel = InOutCS[b].GetLocation() - Pivot;
				const FVector NewLoc = Pivot + NormQ.RotateVector(Rel);
				const FQuat NewRot = (NormQ * InOutCS[b].GetRotation()).GetNormalized();
				InOutCS[b].SetLocation(NewLoc);
				InOutCS[b].SetRotation(NewRot);
			}
		}

		struct FNamedPoseMatrices
		{
			FString Name;
			TArray<FMatrix44f> RefToLocals;
		};

		static void BuildRefToLocalsFromCS(const FSkeletonAnalysis& Sk, const TArray<FTransform>& PosedCS, TArray<FMatrix44f>& OutRefToLocals)
		{
			OutRefToLocals.SetNum(Sk.NumBones);
			for (int32 b = 0; b < Sk.NumBones; ++b)
			{
				OutRefToLocals[b] = Sk.RefBasesInv[b] * FMatrix44f(PosedCS[b].ToMatrixWithScale());
			}
		}

		static void BuildSyntheticStressPoses(const FSkeletonAnalysis& Sk, TArray<FNamedPoseMatrices>& OutPoses)
		{
			if (Sk.NumBones <= 0)
			{
				return;
			}

			// 1. ArmsDown_Idle: rotates upper arms dynamically from their bind-pose angle down to ~12 deg off -CharUp
			//    (exposes A-pose / T-pose Dataflow TransferSkinWeights torso-to-bicep/cuff leakage!).
			if (Sk.UpperArmLIdx != INDEX_NONE || Sk.UpperArmRIdx != INDEX_NONE)
			{
				TArray<FTransform> CS = Sk.RefCS;
				bool bMovedArm = false;
				auto LowerArm = [&](int32 UpperIdx, int32 LowerIdx)
				{
					if (!Sk.RefCS.IsValidIndex(UpperIdx)) return;
					const FVector Start = Sk.RefCS[UpperIdx].GetLocation();
					const FVector End = (LowerIdx != INDEX_NONE) ? Sk.RefCS[LowerIdx].GetLocation() : FVector(Sk.SegTail[UpperIdx]);
					const FVector CurDir = (End - Start).GetSafeNormal();
					if (CurDir.IsNearlyZero()) return;
					const FVector Down = -Sk.CharUp;
					const double CurAngleDeg = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(CurDir, Down), -1.0, 1.0)));
					const double TargetAngleDeg = 12.0;
					if (CurAngleDeg > TargetAngleDeg + 5.0)
					{
						const FVector RotAxis = FVector::CrossProduct(CurDir, Down).GetSafeNormal();
						if (!RotAxis.IsNearlyZero())
						{
							const double DeltaRad = FMath::DegreesToRadians(CurAngleDeg - TargetAngleDeg);
							RotateBoneSubtreeInCS(Sk, CS, UpperIdx, FQuat(RotAxis, DeltaRad));
							bMovedArm = true;
						}
					}
				};
				LowerArm(Sk.UpperArmLIdx, Sk.LowerArmLIdx);
				LowerArm(Sk.UpperArmRIdx, Sk.LowerArmRIdx);
				if (bMovedArm)
				{
					FNamedPoseMatrices P;
					P.Name = TEXT("ArmsDown_Idle");
					BuildRefToLocalsFromCS(Sk, CS, P.RefToLocals);
					OutPoses.Add(MoveTemp(P));
				}
			}

			// 2. ArmsOverhead: elevates arms toward +CharUp (exposes shoulder-strap / armpit spikes and pec bleed).
			if (Sk.UpperArmLIdx != INDEX_NONE || Sk.UpperArmRIdx != INDEX_NONE)
			{
				TArray<FTransform> CS = Sk.RefCS;
				bool bMovedArm = false;
				auto RaiseArm = [&](int32 ClavIdx, int32 UpperIdx, int32 LowerIdx, bool bIsLeftArm)
				{
					if (!Sk.RefCS.IsValidIndex(UpperIdx)) return;
					const FVector Start = Sk.RefCS[UpperIdx].GetLocation();
					const FVector End = (LowerIdx != INDEX_NONE) ? Sk.RefCS[LowerIdx].GetLocation() : FVector(Sk.SegTail[UpperIdx]);
					const FVector CurDir = (End - Start).GetSafeNormal();
					if (CurDir.IsNearlyZero()) return;
					const FVector Up = Sk.CharUp;
					const double CurAngleFromUpDeg = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(CurDir, Up), -1.0, 1.0)));
					const double TargetAngleFromUpDeg = 35.0;
					if (CurAngleFromUpDeg > TargetAngleFromUpDeg + 5.0)
					{
						FVector RotAxis = FVector::CrossProduct(CurDir, Up).GetSafeNormal();
						// Fallback for straight-down bind poses (CurDir ~= -CharUp): abduct laterally in the coronal plane around CharFwd.
						if (RotAxis.IsNearlyZero())
						{
							const FVector OutwardSide = bIsLeftArm ? Sk.CharLeft : -Sk.CharLeft;
							const FQuat TestQ(Sk.CharFwd, 0.25);
							const double Sign = (FVector::DotProduct(TestQ.RotateVector(CurDir), OutwardSide) >= 0.0) ? 1.0 : -1.0;
							RotAxis = Sk.CharFwd * Sign;
						}
						if (!RotAxis.IsNearlyZero())
						{
							const double TotalRad = FMath::DegreesToRadians(CurAngleFromUpDeg - TargetAngleFromUpDeg);
							if (ClavIdx != INDEX_NONE)
							{
								RotateBoneSubtreeInCS(Sk, CS, ClavIdx, FQuat(RotAxis, TotalRad * 0.25));
								RotateBoneSubtreeInCS(Sk, CS, UpperIdx, FQuat(RotAxis, TotalRad * 0.75));
							}
							else
							{
								RotateBoneSubtreeInCS(Sk, CS, UpperIdx, FQuat(RotAxis, TotalRad));
							}
							bMovedArm = true;
						}
					}
				};
				RaiseArm(Sk.ClavicleLIdx, Sk.UpperArmLIdx, Sk.LowerArmLIdx, true);
				RaiseArm(Sk.ClavicleRIdx, Sk.UpperArmRIdx, Sk.LowerArmRIdx, false);
				if (bMovedArm)
				{
					FNamedPoseMatrices P;
					P.Name = TEXT("ArmsOverhead");
					BuildRefToLocalsFromCS(Sk, CS, P.RefToLocals);
					OutPoses.Add(MoveTemp(P));
				}
			}

			// 3. Stride: swings left thigh forward and right thigh backward (exposes L<->R inner-thigh / skirt weight webbing).
			if (Sk.ThighLIdx != INDEX_NONE && Sk.ThighRIdx != INDEX_NONE)
			{
				TArray<FTransform> CS = Sk.RefCS;
				// Determine exact sign around CharLeft that swings -CharUp toward +CharFwd (never assume handedness!).
				const FVector Down = -Sk.CharUp;
				const FQuat TestPos(Sk.CharLeft, FMath::DegreesToRadians(35.0));
				const double Sign = (FVector::DotProduct(TestPos.RotateVector(Down), Sk.CharFwd) >= 0.0) ? 1.0 : -1.0;

				RotateBoneSubtreeInCS(Sk, CS, Sk.ThighLIdx, FQuat(Sk.CharLeft, Sign * FMath::DegreesToRadians(35.0)));
				RotateBoneSubtreeInCS(Sk, CS, Sk.ThighRIdx, FQuat(Sk.CharLeft, -Sign * FMath::DegreesToRadians(25.0)));
				if (Sk.CalfRIdx != INDEX_NONE)
				{
					RotateBoneSubtreeInCS(Sk, CS, Sk.CalfRIdx, FQuat(Sk.CharLeft, -Sign * FMath::DegreesToRadians(20.0)));
				}
				FNamedPoseMatrices P;
				P.Name = TEXT("Stride");
				BuildRefToLocalsFromCS(Sk, CS, P.RefToLocals);
				OutPoses.Add(MoveTemp(P));
			}
		}

		// Evaluates an explicit UAnimSequence or UAnimComposite cleanly in CPU memory (zero mutation to any live component!).
		static bool TryEvaluateAnimationPoseMatrices(
			USkeletalMesh* SkelMesh,
			const FSkeletonAnalysis& Sk,
			UAnimSequenceBase* AnimAsset,
			float SampleTimeSec,
			FNamedPoseMatrices& OutPose)
		{
			if (!IsValid(SkelMesh) || !IsValid(AnimAsset) || Sk.NumBones <= 0)
			{
				return false;
			}
			if (!AnimAsset->IsA<UAnimSequence>() && !AnimAsset->IsA<UAnimComposite>())
			{
				return false;
			}
			// Reject additive animations (UE 5.9 AnimSequence.cpp:1689 fills CompactPose with delta offsets near (0,0,0),
			// which would collapse the entire skeleton to the origin if evaluated as full local transforms).
			if (AnimAsset->GetAdditiveAnimType() != AAT_None)
			{
				return false;
			}
			const USkeleton* MeshSkel = SkelMesh->GetSkeleton();
			const USkeleton* AnimSkel = AnimAsset->GetSkeleton();
			if (!MeshSkel || !AnimSkel)
			{
				return false;
			}
#if WITH_EDITORONLY_DATA
			const bool bSkelCompatible = MeshSkel->IsCompatibleForRuntime(AnimSkel);
#else
			const bool bSkelCompatible = (MeshSkel == AnimSkel) || AnimSkel->IsCompatibleMesh(SkelMesh);
#endif
			if (!bSkelCompatible)
			{
				return false;
			}

			FMemMark Mark(FMemStack::Get());
			TArray<FBoneIndexType> RequiredBones;
			RequiredBones.Reserve(Sk.NumBones);
			for (int32 b = 0; b < Sk.NumBones; ++b)
			{
				RequiredBones.Add(static_cast<FBoneIndexType>(b));
			}
			const UE::Anim::FCurveFilterSettings CurveFilter(UE::Anim::ECurveFilterMode::DisallowAll);
			FBoneContainer BoneContainer(RequiredBones, CurveFilter, *SkelMesh);
			if (!BoneContainer.IsValid())
			{
				return false;
			}

			FCompactPose CompactPose;
			CompactPose.SetBoneContainer(&BoneContainer);
			CompactPose.ResetToRefPose();
			FBlendedCurve Curve;
			UE::Anim::FStackAttributeContainer Attributes;
			FAnimationPoseData PoseData(CompactPose, Curve, Attributes);

			const double PlayLen = FMath::Max(0.0, static_cast<double>(AnimAsset->GetPlayLength()));
			const double ClampedTime = FMath::Clamp(static_cast<double>(SampleTimeSec), 0.0, PlayLen);
			const FAnimExtractContext ExtractCtx(ClampedTime, /*bInExtractRootMotion=*/false);
			AnimAsset->GetAnimationPose(PoseData, ExtractCtx);

			TArray<FTransform> PosedCS = Sk.RefCS;
			for (int32 b = 0; b < Sk.NumBones; ++b)
			{
				const FCompactPoseBoneIndex CIdx = BoneContainer.MakeCompactPoseIndex(FMeshPoseBoneIndex(b));
				FTransform LocalT = (CIdx != INDEX_NONE && CompactPose.IsValidIndex(CIdx))
					? CompactPose[CIdx]
					: SkelMesh->GetRefSkeleton().GetRefBonePose()[b];
				LocalT.NormalizeRotation();
				const int32 P = Sk.ParentIndices[b];
				if (P != INDEX_NONE && P < b)
				{
					PosedCS[b] = LocalT * PosedCS[P];
				}
				else
				{
					PosedCS[b] = LocalT;
				}
				PosedCS[b].NormalizeRotation();
			}

			OutPose.Name = FString::Printf(TEXT("Anim:%s@%.2fs"), *AnimAsset->GetName(), static_cast<float>(ClampedTime));
			BuildRefToLocalsFromCS(Sk, PosedCS, OutPose.RefToLocals);
			return true;
		}

		static FString FormatDominantBonePairForTri(
			const FExtractedSkinMesh& Mesh,
			const FSkeletonAnalysis& Sk,
			int32 I0,
			int32 I1,
			int32 I2)
		{
			TMap<int32, float> BoneWeightSum;
			const int32 Vs[3] = { I0, I1, I2 };
			for (int32 k = 0; k < 3; ++k)
			{
				const int32 V = Vs[k];
				if (!Mesh.Influences.IsValidIndex(V)) continue;
				for (const FBoneInfluence& Inf : Mesh.Influences[V])
				{
					BoneWeightSum.FindOrAdd(Inf.BoneIndex) += Inf.Weight;
				}
			}
			TArray<TPair<int32, float>> Sorted;
			for (const TPair<int32, float>& P : BoneWeightSum)
			{
				Sorted.Add(P);
			}
			Sorted.Sort([](const TPair<int32, float>& A, const TPair<int32, float>& B) { return A.Value > B.Value; });
			if (Sorted.Num() == 0)
			{
				return TEXT("Unweighted");
			}
			if (Sorted.Num() == 1 || !Sk.BoneNames.IsValidIndex(Sorted[1].Key))
			{
				return Sk.BoneNames.IsValidIndex(Sorted[0].Key) ? Sk.BoneNames[Sorted[0].Key].ToString() : TEXT("Unknown");
			}
			// Prefer reporting a kinematically disjoint pair if one exists among the triangle's bones!
			const FVector3f Centroid = (Mesh.RestPositions[I0] + Mesh.RestPositions[I1] + Mesh.RestPositions[I2]) / 3.0f;
			for (int32 a = 0; a < Sorted.Num(); ++a)
			{
				for (int32 b = a + 1; b < Sorted.Num(); ++b)
				{
					if (Sorted[b].Value >= 0.05f && AreRegionsKinematicallyDisjoint(Sk, Sorted[a].Key, Sorted[b].Key, Centroid))
					{
						return FString::Printf(TEXT("%s <-> %s"), *Sk.BoneNames[Sorted[a].Key].ToString(), *Sk.BoneNames[Sorted[b].Key].ToString());
					}
				}
			}
			return FString::Printf(TEXT("%s + %s"), *Sk.BoneNames[Sorted[0].Key].ToString(), *Sk.BoneNames[Sorted[1].Key].ToString());
		}

		// Evaluates geometric health (folded/inverted triangles, edge stretch/compression, UV-seam-safe dihedral creases)
		// for a given vertex position array relative to RestPositions.
		static FDeformationStageMetrics EvaluateStageGeometry(
			const FString& StageLabel,
			const FExtractedSkinMesh& Mesh,
			const FSkeletonAnalysis& Sk,
			const TArray<int32>& VertToCanon,
			const TArray<FVector3f>& StagePositions,
			const TArray<FMatrix44f>* OptionalLbsMats,
			bool bIsRestStage,
			float MaxAllowedStretch,
			float MaxAllowedDihedralDeg,
			TArray<float>* OutPerVertStretch = nullptr,
			TArray<bool>* OutPerTriFolded = nullptr,
			TMap<TPair<int32, int32>, float>* OutBonePairMaxStretch = nullptr)
		{
			FDeformationStageMetrics M;
			M.StageLabel = StageLabel;
			const int32 NumVerts = Mesh.RestPositions.Num();
			const int32 NumTris = Mesh.Indices.Num() / 3;
			if (NumVerts == 0 || NumTris == 0 || StagePositions.Num() != NumVerts)
			{
				return M;
			}
			M.bEvaluated = true;
			M.EvaluatedVertexCount = NumVerts;
			M.EvaluatedTriangleCount = NumTris;

			if (OutPerVertStretch)
			{
				OutPerVertStretch->Init(1.0f, NumVerts);
			}
			if (OutPerTriFolded)
			{
				OutPerTriFolded->Init(false, NumTris);
			}

			TArray<float> EdgeStretches;
			EdgeStretches.Reserve(NumTris * 3);

			// Map canonical undirected welded edge -> incident triangle geometric normals for UV-seam-safe dihedral creases.
			TMap<uint64, TArray<FVector3f, TInlineAllocator<2>>> EdgeTriNormals;
			TMap<uint64, FVector3f> EdgeMidpoints;
			EdgeTriNormals.Reserve(NumTris * 2);

			float WorstSeverityScore = 0.0f;
			int32 WorstTriIdx = INDEX_NONE;
			FVector3f WorstLoc = FVector3f::ZeroVector;
			float MinComp = 1.0f;
			float MaxStretch = 1.0f;

			for (int32 t = 0; t < NumTris; ++t)
			{
				const int32 I0 = static_cast<int32>(Mesh.Indices[t * 3]);
				const int32 I1 = static_cast<int32>(Mesh.Indices[t * 3 + 1]);
				const int32 I2 = static_cast<int32>(Mesh.Indices[t * 3 + 2]);
				if (!Mesh.ValidVertexMask.IsValidIndex(I0) || !Mesh.ValidVertexMask[I0] ||
					!Mesh.ValidVertexMask.IsValidIndex(I1) || !Mesh.ValidVertexMask[I1] ||
					!Mesh.ValidVertexMask.IsValidIndex(I2) || !Mesh.ValidVertexMask[I2])
				{
					continue;
				}

				const FVector3f& R0 = Mesh.RestPositions[I0];
				const FVector3f& R1 = Mesh.RestPositions[I1];
				const FVector3f& R2 = Mesh.RestPositions[I2];
				const FVector3f& P0 = StagePositions[I0];
				const FVector3f& P1 = StagePositions[I1];
				const FVector3f& P2 = StagePositions[I2];
				if (P0.ContainsNaN() || P1.ContainsNaN() || P2.ContainsNaN())
				{
					++M.FoldedOrInvertedTriangleCount;
					if (OutPerTriFolded) (*OutPerTriFolded)[t] = true;
					continue;
				}

				// UE left-handed CW front-face geometric normal: Cross(E2, E1) == (P2 - P0) ^ (P1 - P0).
				const FVector3f RestCross = FVector3f::CrossProduct(R2 - R0, R1 - R0);
				const float RestAreaSq = RestCross.SizeSquared();
				const FVector3f StageCross = FVector3f::CrossProduct(P2 - P0, P1 - P0);
				const float StageAreaSq = StageCross.SizeSquared();

				bool bTriFolded = false;
				if (bIsRestStage)
				{
					if (RestAreaSq <= kDegenerateTriAreaSqCm4)
					{
						bTriFolded = true;
					}
					else
					{
						// Check if rest triangle geometric winding completely opposes its own authored shading normals
						// (catches inverted-winding / folded rest triangles cleanly without false-firing on smooth curves).
						const FVector3f RestN = RestCross.GetSafeNormal();
						FVector3f AvgVertN = (Mesh.RestTriAuthoredNormals.IsValidIndex(t) && !Mesh.RestTriAuthoredNormals[t].IsNearlyZero())
							? Mesh.RestTriAuthoredNormals[t]
							: (Mesh.RestVertexNormals[I0] + Mesh.RestVertexNormals[I1] + Mesh.RestVertexNormals[I2]).GetSafeNormal();
						if (!AvgVertN.IsNearlyZero() && FVector3f::DotProduct(RestN, AvgVertN) < -0.5f)
						{
							bTriFolded = true;
						}
					}
				}
				else if (RestAreaSq > kDegenerateTriAreaSqCm4)
				{
					// Area collapse (< 4% of rest area -> 0.04^2 = 0.0016 area-squared ratio).
					if (StageAreaSq < RestAreaSq * 0.0016f)
					{
						bTriFolded = true;
					}
					else if (OptionalLbsMats && OptionalLbsMats->Num() == NumVerts)
					{
						// Compare posed geometric normal against the triangle's own average bone-rotated rest normal
						// (100% rigid-rotation invariant even when an arm rotates 140 degrees!).
						const FVector3f RestN = RestCross.GetSafeNormal();
						const FVector3f ExpN0 = (*OptionalLbsMats)[I0].TransformVector(RestN);
						const FVector3f ExpN1 = (*OptionalLbsMats)[I1].TransformVector(RestN);
						const FVector3f ExpN2 = (*OptionalLbsMats)[I2].TransformVector(RestN);
						const FVector3f ExpectedN = (ExpN0 + ExpN1 + ExpN2).GetSafeNormal();
						const FVector3f StageN = StageCross.GetSafeNormal();
						if (!ExpectedN.IsNearlyZero() && FVector3f::DotProduct(StageN, ExpectedN) < -0.25f)
						{
							bTriFolded = true;
						}
					}
				}

				const FVector3f TriCenter = (P0 + P1 + P2) / 3.0f;
				if (bTriFolded)
				{
					++M.FoldedOrInvertedTriangleCount;
					if (OutPerTriFolded) (*OutPerTriFolded)[t] = true;
					const float Score = 10.0f;
					if (Score > WorstSeverityScore)
					{
						WorstSeverityScore = Score;
						WorstTriIdx = t;
						WorstLoc = TriCenter;
					}
				}

				// Edge stretch / compression (meaningful on Stage B & C; trivially 1.0 on Stage A).
				if (!bIsRestStage)
				{
					const int32 PairA[3] = { I0, I1, I2 };
					const int32 PairB[3] = { I1, I2, I0 };
					float TriMaxStretch = 1.0f;
					for (int32 e = 0; e < 3; ++e)
					{
						const int32 A = PairA[e];
						const int32 B = PairB[e];
						const float RestL = FVector3f::Distance(Mesh.RestPositions[A], Mesh.RestPositions[B]);
						if (RestL <= 0.05f)
						{
							continue;
						}
						const float CurL = FVector3f::Distance(StagePositions[A], StagePositions[B]);
						const float Ratio = CurL / RestL;
						EdgeStretches.Add(Ratio);
						MaxStretch = FMath::Max(MaxStretch, Ratio);
						MinComp = FMath::Min(MinComp, Ratio);
						TriMaxStretch = FMath::Max(TriMaxStretch, Ratio);
						if (OutPerVertStretch)
						{
							(*OutPerVertStretch)[A] = FMath::Max((*OutPerVertStretch)[A], Ratio);
							(*OutPerVertStretch)[B] = FMath::Max((*OutPerVertStretch)[B], Ratio);
						}
						if (Ratio > MaxAllowedStretch)
						{
							++M.StretchedEdgeCount;
							if (OutBonePairMaxStretch && Mesh.Influences[A].Num() > 0 && Mesh.Influences[B].Num() > 0)
							{
								for (const FBoneInfluence& IA : Mesh.Influences[A])
								{
									if (IA.Weight < 0.05f) continue;
									for (const FBoneInfluence& IB : Mesh.Influences[B])
									{
										if (IB.Weight < 0.05f || IA.BoneIndex == IB.BoneIndex) continue;
										const TPair<int32, int32> Key(FMath::Min(IA.BoneIndex, IB.BoneIndex), FMath::Max(IA.BoneIndex, IB.BoneIndex));
										float& Best = OutBonePairMaxStretch->FindOrAdd(Key, 1.0f);
										Best = FMath::Max(Best, Ratio);
									}
								}
							}
						}
					}
					if (TriMaxStretch > WorstSeverityScore && TriMaxStretch > MaxAllowedStretch)
					{
						WorstSeverityScore = TriMaxStretch;
						WorstTriIdx = t;
						WorstLoc = TriCenter;
					}
				}

				// Accumulate welded canonical edge normals for UV-seam-safe dihedral crease calculation.
				if (StageAreaSq > kDegenerateTriAreaSqCm4)
				{
					const FVector3f StageN = StageCross.GetSafeNormal();
					const int32 C0 = VertToCanon.IsValidIndex(I0) ? VertToCanon[I0] : I0;
					const int32 C1 = VertToCanon.IsValidIndex(I1) ? VertToCanon[I1] : I1;
					const int32 C2 = VertToCanon.IsValidIndex(I2) ? VertToCanon[I2] : I2;
					const int32 ECs[3][2] = { { C0, C1 }, { C1, C2 }, { C2, C0 } };
					const FVector3f EMids[3] = { (P0 + P1) * 0.5f, (P1 + P2) * 0.5f, (P2 + P0) * 0.5f };
					for (int32 e = 0; e < 3; ++e)
					{
						const int32 Lo = FMath::Min(ECs[e][0], ECs[e][1]);
						const int32 Hi = FMath::Max(ECs[e][0], ECs[e][1]);
						if (Lo < 0 || Lo == Hi) continue;
						const uint64 EdgeKey = (static_cast<uint64>(static_cast<uint32>(Lo)) << 32) | static_cast<uint64>(static_cast<uint32>(Hi));
						EdgeTriNormals.FindOrAdd(EdgeKey).Add(StageN);
						EdgeMidpoints.FindOrAdd(EdgeKey) = EMids[e];
					}
				}
			}

			// Compute UV-seam-safe manifold interior dihedral creases (strictly 2-triangle manifold edges; excludes open hems/double-wall edges).
			for (const TPair<uint64, TArray<FVector3f, TInlineAllocator<2>>>& Pair : EdgeTriNormals)
			{
				if (Pair.Value.Num() != 2)
				{
					continue;
				}
				const float Dot = FMath::Clamp(FVector3f::DotProduct(Pair.Value[0], Pair.Value[1]), -1.0f, 1.0f);
				const float AngleDeg = FMath::RadiansToDegrees(FMath::Acos(Dot));
				M.MaxDihedralCreaseDeg = FMath::Max(M.MaxDihedralCreaseDeg, AngleDeg);
				if (AngleDeg > MaxAllowedDihedralDeg)
				{
					++M.SharpCreaseEdgeCount;
					if (WorstTriIdx == INDEX_NONE)
					{
						if (const FVector3f* Mid = EdgeMidpoints.Find(Pair.Key))
						{
							WorstLoc = *Mid;
						}
					}
				}
			}

			M.MaxEdgeStretchRatio = MaxStretch;
			M.MinEdgeCompressionRatio = MinComp;
			if (EdgeStretches.Num() > 0)
			{
				EdgeStretches.Sort();
				const int32 P99Idx = FMath::Clamp(FMath::RoundToInt32(0.99 * static_cast<double>(EdgeStretches.Num() - 1)), 0, EdgeStretches.Num() - 1);
				M.P99EdgeStretchRatio = EdgeStretches[P99Idx];
			}

			M.WorstDefectLocationCm = FVector(WorstLoc);
			if (WorstTriIdx != INDEX_NONE)
			{
				const int32 I0 = static_cast<int32>(Mesh.Indices[WorstTriIdx * 3]);
				const int32 I1 = static_cast<int32>(Mesh.Indices[WorstTriIdx * 3 + 1]);
				const int32 I2 = static_cast<int32>(Mesh.Indices[WorstTriIdx * 3 + 2]);
				M.WorstDefectBonePair = FormatDominantBonePairForTri(Mesh, Sk, I0, I1, I2);
			}

			return M;
		}

		// Simple pure-C++ orthographic Z-buffered clay software rasterizer for the 4-panel diagnostic strip PNG.
		static void RasterizeMeshOrthoClayPanel(
			const FExtractedSkinMesh& Mesh,
			const FSkeletonAnalysis& Sk,
			const TArray<FVector3f>& Positions,
			const TArray<FColor>* OptionalPerVertHighlight,
			const TArray<bool>* OptionalPerTriFolded,
			const FBox3f& SharedBounds,
			int32 PanelRes,
			TArray<FColor>& OutPanel,
			const FVector3f* OptionalReticlePos = nullptr)
		{
			OutPanel.Init(FColor(14, 18, 25, 255), PanelRes * PanelRes);
			if (Positions.Num() != Mesh.RestPositions.Num() || Mesh.Indices.Num() < 3 || !SharedBounds.IsValid)
			{
				return;
			}

			const FVector3f CamRight = FVector3f(Sk.CharLeft).GetSafeNormal();
			const FVector3f CamUp = FVector3f(Sk.CharUp).GetSafeNormal();
			// Front view looks from +CharFwd toward -CharFwd so character faces viewer cleanly.
			const FVector3f CamFwd = -FVector3f(Sk.CharFwd).GetSafeNormal();

			// Project SharedBounds corners onto (CamRight, CamUp) to fit the character cleanly with 10% padding.
			float MinU = FLT_MAX, MaxU = -FLT_MAX, MinV = FLT_MAX, MaxV = -FLT_MAX;
			FVector3f Corners[8];
			SharedBounds.GetVertices(Corners);
			for (int32 i = 0; i < 8; ++i)
			{
				const float U = FVector3f::DotProduct(Corners[i], CamRight);
				const float V = FVector3f::DotProduct(Corners[i], CamUp);
				MinU = FMath::Min(MinU, U);
				MaxU = FMath::Max(MaxU, U);
				MinV = FMath::Min(MinV, V);
				MaxV = FMath::Max(MaxV, V);
			}
			const float Span = FMath::Max(FMath::Max(MaxU - MinU, MaxV - MinV), 1.0f) * 1.12f;
			const float MidU = 0.5f * (MinU + MaxU);
			const float MidV = 0.5f * (MinV + MaxV);

			auto ProjectToPixel = [&](const FVector3f& P, float& OutPx, float& OutPy, float& OutDepth)
			{
				const float U = FVector3f::DotProduct(P, CamRight);
				const float V = FVector3f::DotProduct(P, CamUp);
				// In UE's LH frame with CamFwd=-CharFwd and CamUp=+CharUp, screen-right is +CharLeft (+U),
				// so character left sits on screen-right matching a front-facing UE camera.
				OutPx = (0.5f + (U - MidU) / Span) * static_cast<float>(PanelRes - 1);
				OutPy = (0.5f - (V - MidV) / Span) * static_cast<float>(PanelRes - 1);
				OutDepth = FVector3f::DotProduct(P, CamFwd);
			};

			TArray<float> ZBuf;
			ZBuf.Init(FLT_MAX, PanelRes * PanelRes);

			const int32 NumTris = Mesh.Indices.Num() / 3;
			for (int32 t = 0; t < NumTris; ++t)
			{
				const int32 I0 = static_cast<int32>(Mesh.Indices[t * 3]);
				const int32 I1 = static_cast<int32>(Mesh.Indices[t * 3 + 1]);
				const int32 I2 = static_cast<int32>(Mesh.Indices[t * 3 + 2]);
				if (!Positions.IsValidIndex(I0) || !Positions.IsValidIndex(I1) || !Positions.IsValidIndex(I2))
				{
					continue;
				}
				const FVector3f& P0 = Positions[I0];
				const FVector3f& P1 = Positions[I1];
				const FVector3f& P2 = Positions[I2];
				if (P0.ContainsNaN() || P1.ContainsNaN() || P2.ContainsNaN() ||
					P0.GetAbsMax() >= kMaxReasonableCoordCm ||
					P1.GetAbsMax() >= kMaxReasonableCoordCm ||
					P2.GetAbsMax() >= kMaxReasonableCoordCm)
				{
					continue;
				}

				float X0, Y0, Z0, X1, Y1, Z1, X2, Y2, Z2;
				ProjectToPixel(P0, X0, Y0, Z0);
				ProjectToPixel(P1, X1, Y1, Z1);
				ProjectToPixel(P2, X2, Y2, Z2);

				const float Area = (X1 - X0) * (Y2 - Y0) - (Y1 - Y0) * (X2 - X0);
				if (!FMath::IsFinite(Area) || FMath::Abs(Area) < 1.0e-3f)
				{
					continue;
				}
				const float InvArea = 1.0f / Area;

				const FVector3f TriN = FVector3f::CrossProduct(P2 - P0, P1 - P0).GetSafeNormal();
				const FColor Clay = ShadeClayNormal(FVector(TriN), FVector(CamFwd), FVector(CamRight), FVector(CamUp));
				const bool bFolded = (OptionalPerTriFolded && OptionalPerTriFolded->IsValidIndex(t) && (*OptionalPerTriFolded)[t]);

				const float MaxPxF = static_cast<float>(PanelRes - 1);
				const int32 MinX = FMath::FloorToInt(FMath::Clamp(FMath::Min3(X0, X1, X2), 0.0f, MaxPxF));
				const int32 MaxX = FMath::CeilToInt(FMath::Clamp(FMath::Max3(X0, X1, X2), 0.0f, MaxPxF));
				const int32 MinY = FMath::FloorToInt(FMath::Clamp(FMath::Min3(Y0, Y1, Y2), 0.0f, MaxPxF));
				const int32 MaxY = FMath::CeilToInt(FMath::Clamp(FMath::Max3(Y0, Y1, Y2), 0.0f, MaxPxF));

				for (int32 py = MinY; py <= MaxY; ++py)
				{
					const float Fy = static_cast<float>(py) + 0.5f;
					for (int32 px = MinX; px <= MaxX; ++px)
					{
						const float Fx = static_cast<float>(px) + 0.5f;
						const float W0 = ((X1 - Fx) * (Y2 - Fy) - (Y1 - Fy) * (X2 - Fx)) * InvArea;
						const float W1 = ((X2 - Fx) * (Y0 - Fy) - (Y2 - Fy) * (X0 - Fx)) * InvArea;
						const float W2 = 1.0f - W0 - W1;
						if (W0 < -1.0e-4f || W1 < -1.0e-4f || W2 < -1.0e-4f)
						{
							continue;
						}
						const float Depth = W0 * Z0 + W1 * Z1 + W2 * Z2;
						const int32 PixIdx = py * PanelRes + px;
						if (Depth < ZBuf[PixIdx])
						{
							ZBuf[PixIdx] = Depth;
							if (bFolded)
							{
								OutPanel[PixIdx] = FColor(255, 45, 55, 255);
							}
							else if (OptionalPerVertHighlight && OptionalPerVertHighlight->Num() == Positions.Num())
							{
								const FColor& H0 = (*OptionalPerVertHighlight)[I0];
								const FColor& H1 = (*OptionalPerVertHighlight)[I1];
								const FColor& H2 = (*OptionalPerVertHighlight)[I2];
								const float Alpha = FMath::Clamp((W0 * H0.A + W1 * H1.A + W2 * H2.A) / 255.0f, 0.0f, 1.0f);
								if (Alpha > 0.05f)
								{
									const float R = W0 * H0.R + W1 * H1.R + W2 * H2.R;
									const float G = W0 * H0.G + W1 * H1.G + W2 * H2.G;
									const float B = W0 * H0.B + W1 * H1.B + W2 * H2.B;
									OutPanel[PixIdx] = FColor(
										static_cast<uint8>(FMath::Clamp(FMath::Lerp(static_cast<float>(Clay.R), R, Alpha), 0.0f, 255.0f)),
										static_cast<uint8>(FMath::Clamp(FMath::Lerp(static_cast<float>(Clay.G), G, Alpha), 0.0f, 255.0f)),
										static_cast<uint8>(FMath::Clamp(FMath::Lerp(static_cast<float>(Clay.B), B, Alpha), 0.0f, 255.0f)),
										255);
								}
								else
								{
									OutPanel[PixIdx] = Clay;
								}
							}
							else
							{
								OutPanel[PixIdx] = Clay;
							}
						}
					}
				}
			}

			if (OptionalReticlePos && !OptionalReticlePos->ContainsNaN() && OptionalReticlePos->GetAbsMax() < kMaxReasonableCoordCm)
			{
				float Rx, Ry, Rz;
				ProjectToPixel(*OptionalReticlePos, Rx, Ry, Rz);
				if (FMath::IsFinite(Rx) && FMath::IsFinite(Ry))
				{
					const int32 Ix = FMath::RoundToInt32(static_cast<double>(FMath::Clamp(Rx, 10.0f, static_cast<float>(PanelRes - 11))));
					const int32 Iy = FMath::RoundToInt32(static_cast<double>(FMath::Clamp(Ry, 10.0f, static_cast<float>(PanelRes - 11))));
					DrawRectOutline(OutPanel, PanelRes, PanelRes, Ix - 12, Iy - 12, Ix + 12, Iy + 12, FColor(255, 235, 70, 255), 2);
					DrawLineSegment(OutPanel, PanelRes, PanelRes, Ix - 18, Iy, Ix - 6, Iy, FColor(255, 235, 70, 255), 1);
					DrawLineSegment(OutPanel, PanelRes, PanelRes, Ix + 6, Iy, Ix + 18, Iy, FColor(255, 235, 70, 255), 1);
					DrawLineSegment(OutPanel, PanelRes, PanelRes, Ix, Iy - 18, Ix, Iy - 6, FColor(255, 235, 70, 255), 1);
					DrawLineSegment(OutPanel, PanelRes, PanelRes, Ix, Iy + 6, Ix, Iy + 18, FColor(255, 235, 70, 255), 1);
				}
			}
		}

		static void FillSolidRect(
			TArray<FColor>& Canvas,
			int32 CanvasW,
			int32 CanvasH,
			int32 MinX,
			int32 MinY,
			int32 MaxX,
			int32 MaxY,
			const FColor& Color)
		{
			const int32 X0 = FMath::Clamp(MinX, 0, CanvasW);
			const int32 X1 = FMath::Clamp(MaxX, 0, CanvasW);
			const int32 Y0 = FMath::Clamp(MinY, 0, CanvasH);
			const int32 Y1 = FMath::Clamp(MaxY, 0, CanvasH);
			for (int32 y = Y0; y < Y1; ++y)
			{
				FColor* Row = Canvas.GetData() + y * CanvasW;
				for (int32 x = X0; x < X1; ++x)
				{
					Row[x] = Color;
				}
			}
		}

		static FString TruncLabel(const FString& In, int32 MaxChars)
		{
			if (In.Len() <= MaxChars) return In;
			return (MaxChars > 3) ? (In.Left(MaxChars - 2) + TEXT("..")) : In.Left(MaxChars);
		}

		static bool ComposeSkinWeightDiagnosticStripPng(
			const FString& OutputPngPath,
			int32 PanelRes,
			const TArray<FColor>& PanelRest,
			const TArray<FColor>& PanelPosed,
			const TArray<FColor>& PanelLeak,
			const FSkinWeightOpticsReport& Report)
		{
			if (OutputPngPath.IsEmpty() || PanelRes < 128)
			{
				return false;
			}
			const int32 HeaderH = 26;
			const int32 FooterH = 38;
			const int32 Gap = 4;
			const int32 CanvasW = 4 * PanelRes + 3 * Gap;
			const int32 CanvasH = HeaderH + PanelRes + FooterH;
			const int32 HeaderScale = (PanelRes >= 360) ? 2 : 1;
			const int32 MaxHeaderChars = FMath::Max((PanelRes - 16) / (6 * HeaderScale), 10);
			const int32 HeaderTextY = (HeaderScale == 2) ? 6 : 9;

			TArray<FColor> Canvas;
			Canvas.Init(FColor(14, 17, 23, 255), CanvasW * CanvasH);

			auto Blit = [&](int32 Idx, const TArray<FColor>& Src, const FString& Title, const FColor& TitleCol)
			{
				const int32 Ox = Idx * (PanelRes + Gap);
				FillSolidRect(Canvas, CanvasW, CanvasH, Ox, 0, Ox + PanelRes, HeaderH, FColor(22, 27, 36, 255));
				DrawBitmapText(Canvas, CanvasW, CanvasH, TruncLabel(Title, MaxHeaderChars), Ox + 8, HeaderTextY, TitleCol, HeaderScale);
				if (Src.Num() == PanelRes * PanelRes)
				{
					for (int32 y = 0; y < PanelRes; ++y)
					{
						FMemory::Memcpy(
							Canvas.GetData() + (HeaderH + y) * CanvasW + Ox,
							Src.GetData() + y * PanelRes,
							static_cast<SIZE_T>(PanelRes) * sizeof(FColor));
					}
				}
				DrawRectOutline(Canvas, CanvasW, CanvasH, Ox, HeaderH, Ox + PanelRes - 1, HeaderH + PanelRes - 1, FColor(55, 65, 82, 255), 1);
			};

			const bool bPanel2IsStageC = (Report.PrimaryDefectStage == TEXT("STAGE_C_CLOTH_OR_DEFORMER") && Report.StageC_LiveGpuOrSim.bEvaluated);
			const FDeformationStageMetrics& Panel2Stage = bPanel2IsStageC ? Report.StageC_LiveGpuOrSim : Report.StageB_PosedLbs;
			Blit(0, PanelRest, FString::Printf(TEXT("1 REST (FOLD %d)"), Report.StageA_RestPose.FoldedOrInvertedTriangleCount),
				Report.StageA_RestPose.FoldedOrInvertedTriangleCount > 0 ? FColor(255, 100, 95, 255) : FColor(220, 232, 245, 255));
			Blit(1, PanelPosed, FString::Printf(TEXT("%s (%.2fX F%d)"), bPanel2IsStageC ? TEXT("2 SIM") : TEXT("2 LBS"), Panel2Stage.MaxEdgeStretchRatio, Panel2Stage.FoldedOrInvertedTriangleCount),
				(Panel2Stage.FoldedOrInvertedTriangleCount > 0 || Panel2Stage.StretchedEdgeCount > 0) ? FColor(255, 110, 80, 255) : FColor(130, 230, 165, 255));
			Blit(2, PanelLeak, FString::Printf(TEXT("3 LEAKS (%dV)"), Report.CrossRegionLeakVertexCount),
				Report.CrossRegionLeakVertexCount > 0 ? FColor(255, 90, 220, 255) : FColor(135, 210, 255, 255));

			// Panel 4: 3-Stage Attribution Bar Chart & Top Leaked Bone Pairs.
			{
				const int32 Ox = 3 * (PanelRes + Gap);
				const int32 Oy = HeaderH;
				FillSolidRect(Canvas, CanvasW, CanvasH, Ox, 0, Ox + PanelRes, HeaderH, FColor(22, 27, 36, 255));
				DrawBitmapText(Canvas, CanvasW, CanvasH, TruncLabel(TEXT("4 STAGE DELTA & LEAKS"), MaxHeaderChars), Ox + 8, HeaderTextY, FColor(245, 210, 110, 255), HeaderScale);
				FillSolidRect(Canvas, CanvasW, CanvasH, Ox, Oy, Ox + PanelRes, Oy + PanelRes, FColor(16, 20, 27, 255));

				const int32 MaxChars = FMath::Max((PanelRes - 16) / 6, 18);
				int32 CurY = Oy + 10;
				DrawBitmapText(Canvas, CanvasW, CanvasH, TruncLabel(FString::Printf(TEXT("STAGE: %s"), *Report.PrimaryDefectStage), MaxChars),
					Ox + 8, CurY, Report.bPassed ? FColor(120, 240, 155, 255) : FColor(255, 120, 100, 255), 1);
				CurY += 16;

				const FDeformationStageMetrics* Stages[3] = { &Report.StageA_RestPose, &Report.StageB_PosedLbs, &Report.StageC_LiveGpuOrSim };
				const TCHAR* Names[3] = { TEXT("A REST"), TEXT("B LBS "), TEXT("C SIM ") };
				const FColor Cols[3] = { FColor(95, 180, 245, 255), FColor(245, 145, 75, 255), FColor(220, 95, 225, 255) };
				const int32 BarW = FMath::Max(PanelRes - 16, 40);

				for (int32 s = 0; s < 3; ++s)
				{
					const FDeformationStageMetrics& SM = *Stages[s];
					const FString RowText = SM.bEvaluated
						? FString::Printf(TEXT("%s FOLD=%d STR=%.2fX CR=%.0fD"), Names[s], SM.FoldedOrInvertedTriangleCount, SM.MaxEdgeStretchRatio, SM.MaxDihedralCreaseDeg)
						: FString::Printf(TEXT("%s (NOT EVALUATED)"), Names[s]);
					DrawBitmapText(Canvas, CanvasW, CanvasH, TruncLabel(RowText, MaxChars), Ox + 8, CurY, FColor(218, 228, 240, 255), 1);
					CurY += 10;
					FillSolidRect(Canvas, CanvasW, CanvasH, Ox + 8, CurY, Ox + 8 + BarW, CurY + 8, FColor(30, 36, 48, 255));
					if (SM.bEvaluated)
					{
						const float NormSeverity = FMath::Clamp(
							FMath::Max3(
								static_cast<float>(SM.FoldedOrInvertedTriangleCount) / 25.0f,
								FMath::Max(0.0f, SM.MaxEdgeStretchRatio - 1.0f) / 1.5f,
								FMath::Max(0.0f, SM.MaxDihedralCreaseDeg - 90.0f) / 90.0f),
							0.02f, 1.0f);
						const int32 FillW = FMath::Clamp(FMath::RoundToInt32(static_cast<double>(NormSeverity * BarW)), 2, BarW);
						FillSolidRect(Canvas, CanvasW, CanvasH, Ox + 8, CurY, Ox + 8 + FillW, CurY + 8, Cols[s]);
					}
					CurY += 14;
				}

				DrawLineSegment(Canvas, CanvasW, CanvasH, Ox + 8, CurY, Ox + PanelRes - 8, CurY, FColor(55, 65, 82, 255), 1);
				CurY += 8;

				DrawBitmapText(Canvas, CanvasW, CanvasH, TruncLabel(FString::Printf(TEXT("TOP WEIGHT LEAK PAIRS (%d)"), Report.TopBonePairOffenders.Num()), MaxChars),
					Ox + 8, CurY, FColor(255, 130, 225, 255), 1);
				CurY += 13;

				if (Report.TopBonePairOffenders.Num() == 0)
				{
					DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("NONE DETECTED (CLEAN WEIGHTS)"), Ox + 8, CurY, FColor(125, 230, 155, 255), 1);
				}
				else
				{
					for (int32 i = 0; i < FMath::Min(Report.TopBonePairOffenders.Num(), 6) && CurY + 20 < Oy + PanelRes - 6; ++i)
					{
						const FSkinWeightLeakOffender& Off = Report.TopBonePairOffenders[i];
						const FString Line1 = FString::Printf(TEXT("%s <- %s"), *Off.HostBoneName, *Off.LeakedBoneName);
						const FString Line2 = FString::Printf(TEXT("  %dV MAXW=%.2f STR=%.2fX"), Off.AffectedVertexCount, Off.MaxLeakedWeight, Off.PeakPoseStretchRatio);
						DrawBitmapText(Canvas, CanvasW, CanvasH, TruncLabel(Line1, MaxChars), Ox + 8, CurY, FColor(250, 220, 240, 255), 1);
						CurY += 10;
						DrawBitmapText(Canvas, CanvasW, CanvasH, TruncLabel(Line2, MaxChars), Ox + 8, CurY, FColor(255, 160, 120, 255), 1);
						CurY += 12;
					}
				}
				DrawRectOutline(Canvas, CanvasW, CanvasH, Ox, Oy, Ox + PanelRes - 1, Oy + PanelRes - 1, FColor(55, 65, 82, 255), 1);
			}

			// Footer banner.
			const int32 FootY = HeaderH + PanelRes;
			FillSolidRect(Canvas, CanvasW, CanvasH, 0, FootY, CanvasW, CanvasH, Report.bPassed ? FColor(18, 42, 28, 255) : FColor(58, 20, 22, 255));
			const int32 MaxFootChars = FMath::Max((CanvasW - 20) / 6, 40);
			const FString Foot1 = FString::Printf(
				TEXT("%s [%s] | STAGE=%s | TARGET=%s (LOD%d, %dV/%dT)"),
				Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
				*Report.FailureCode,
				*Report.PrimaryDefectStage,
				*TruncLabel(Report.TargetName, 26),
				Report.EvaluatedLod,
				Report.TotalVertexCount,
				Report.TotalTriangleCount);
			const FString Foot2 = FString::Printf(
				TEXT("LEAKS=%dV (MAXW=%.2f) UNNORM=%dV | REST F=%d | LBS F=%d STR=%.2fX | SIM F=%d STR=%.2fX"),
				Report.CrossRegionLeakVertexCount,
				Report.MaxLeakedCrossRegionWeight,
				Report.ZeroOrUnnormalizedVertexCount,
				Report.StageA_RestPose.FoldedOrInvertedTriangleCount,
				Report.StageB_PosedLbs.FoldedOrInvertedTriangleCount,
				Report.StageB_PosedLbs.MaxEdgeStretchRatio,
				Report.StageC_LiveGpuOrSim.bEvaluated ? Report.StageC_LiveGpuOrSim.FoldedOrInvertedTriangleCount : 0,
				Report.StageC_LiveGpuOrSim.bEvaluated ? Report.StageC_LiveGpuOrSim.MaxEdgeStretchRatio : 1.0f);
			DrawBitmapText(Canvas, CanvasW, CanvasH, TruncLabel(Foot1, MaxFootChars), 10, FootY + 5, Report.bPassed ? FColor(150, 255, 185, 255) : FColor(255, 160, 150, 255), 1);
			DrawBitmapText(Canvas, CanvasW, CanvasH, TruncLabel(Foot2, MaxFootChars), 10, FootY + 20, FColor(200, 212, 228, 255), 1);

			return SaveColorBufferToPng(FPaths::ConvertRelativePathToFull(OutputPngPath), CanvasW, CanvasH, Canvas);
		}

		static FString SerializeReportToJson(const FSkinWeightOpticsReport& R)
		{
			TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
			Root->SetBoolField(TEXT("passed"), R.bPassed);
			Root->SetBoolField(TEXT("used_hardware_rhi"), R.bUsedHardwareRhi);
			Root->SetStringField(TEXT("target_name"), R.TargetName);
			Root->SetNumberField(TEXT("evaluated_lod"), R.EvaluatedLod);
			Root->SetStringField(TEXT("primary_defect_stage"), R.PrimaryDefectStage);
			Root->SetStringField(TEXT("failure_code"), R.FailureCode);

			TArray<TSharedPtr<FJsonValue>> CodesArr;
			for (const FString& C : R.FailureCodes)
			{
				CodesArr.Add(MakeShared<FJsonValueString>(C));
			}
			Root->SetArrayField(TEXT("failure_codes"), CodesArr);

			Root->SetNumberField(TEXT("total_vertex_count"), R.TotalVertexCount);
			Root->SetNumberField(TEXT("total_triangle_count"), R.TotalTriangleCount);
			Root->SetNumberField(TEXT("bone_count"), R.BoneCount);
			Root->SetNumberField(TEXT("max_influences_per_vertex"), R.MaxInfluencesPerVertex);
			Root->SetNumberField(TEXT("zero_or_unnormalized_vertex_count"), R.ZeroOrUnnormalizedVertexCount);
			Root->SetNumberField(TEXT("cross_region_leak_vertex_count"), R.CrossRegionLeakVertexCount);
			Root->SetNumberField(TEXT("max_leaked_cross_region_weight"), R.MaxLeakedCrossRegionWeight);
			Root->SetNumberField(TEXT("max_helper_bone_scale_divergence"), R.MaxHelperBoneScaleDivergence);
			Root->SetNumberField(TEXT("helper_bone_scale_buckle_count"), R.HelperBoneScaleBuckleCount);
			Root->SetStringField(TEXT("worst_helper_bone_scale_pair"), R.WorstHelperBoneScalePair);

			auto StageToJson = [](const FDeformationStageMetrics& S) -> TSharedRef<FJsonObject>
			{
				TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
				O->SetBoolField(TEXT("evaluated"), S.bEvaluated);
				O->SetStringField(TEXT("stage_label"), S.StageLabel);
				O->SetNumberField(TEXT("folded_or_inverted_triangles"), S.FoldedOrInvertedTriangleCount);
				O->SetNumberField(TEXT("max_edge_stretch_ratio"), S.MaxEdgeStretchRatio);
				O->SetNumberField(TEXT("p99_edge_stretch_ratio"), S.P99EdgeStretchRatio);
				O->SetNumberField(TEXT("min_edge_compression_ratio"), S.MinEdgeCompressionRatio);
				O->SetNumberField(TEXT("stretched_edge_count"), S.StretchedEdgeCount);
				O->SetNumberField(TEXT("max_dihedral_crease_deg"), S.MaxDihedralCreaseDeg);
				O->SetNumberField(TEXT("sharp_crease_edge_count"), S.SharpCreaseEdgeCount);
				O->SetStringField(TEXT("worst_defect_bone_pair"), S.WorstDefectBonePair);
				return O;
			};
			Root->SetObjectField(TEXT("stage_a_rest_pose"), StageToJson(R.StageA_RestPose));
			Root->SetObjectField(TEXT("stage_b_posed_lbs"), StageToJson(R.StageB_PosedLbs));
			Root->SetObjectField(TEXT("stage_c_live_gpu_or_sim"), StageToJson(R.StageC_LiveGpuOrSim));

			TArray<TSharedPtr<FJsonValue>> OffArr;
			for (const FSkinWeightLeakOffender& Off : R.TopBonePairOffenders)
			{
				TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
				O->SetStringField(TEXT("host_bone"), Off.HostBoneName);
				O->SetStringField(TEXT("host_region"), Off.HostRegion);
				O->SetStringField(TEXT("leaked_bone"), Off.LeakedBoneName);
				O->SetStringField(TEXT("leaked_region"), Off.LeakedRegion);
				O->SetNumberField(TEXT("affected_vertices"), Off.AffectedVertexCount);
				O->SetNumberField(TEXT("max_leaked_weight"), Off.MaxLeakedWeight);
				O->SetNumberField(TEXT("mean_leaked_weight"), Off.MeanLeakedWeight);
				O->SetBoolField(TEXT("verified_by_pose_strain"), Off.bVerifiedByPoseStrain);
				O->SetNumberField(TEXT("peak_pose_stretch_ratio"), Off.PeakPoseStretchRatio);
				OffArr.Add(MakeShared<FJsonValueObject>(O));
			}
			Root->SetArrayField(TEXT("top_bone_pair_offenders"), OffArr);

			FString OutStr;
			const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&OutStr);
			FJsonSerializer::Serialize(Root, Writer);
			return OutStr;
		}
	} // namespace SkinWeightOpticsInternal

	FSkinWeightOpticsReport AuditSkeletalSkinWeightsAndDeformationStages(
		UObject* TargetMeshOrComponent,
		UAnimSequenceBase* OptionalAnimationAsset,
		const FSkinWeightOpticsConfig& Config)
	{
		using namespace SkinWeightOpticsInternal;

		FSkinWeightOpticsReport Report;
		Report.PrimaryDefectStage = TEXT("INVALID_INPUT");
		Report.bUsedHardwareRhi = (!GUsingNullRHI && GDynamicRHI != nullptr && FApp::CanEverRender());

		if (!IsValid(TargetMeshOrComponent) || TargetMeshOrComponent->IsTemplate())
		{
			Report.bPassed = false;
			Report.FailureCode = TEXT("SKIN_WEIGHT_INVALID_TARGET");
			Report.FailureCodes.Add(TEXT("SKIN_WEIGHT_INVALID_TARGET"));
			Report.SummaryLog = TEXT("[AgentDataOptics — SkinWeightOptics] FAIL: TargetMeshOrComponent is null, invalid, or a CDO/template.");
			Report.SummaryJson = SerializeReportToJson(Report);
			return Report;
		}

		USkinnedMeshComponent* SkinnedComp = Cast<USkinnedMeshComponent>(TargetMeshOrComponent);
		USkinnedAsset* SkinnedAsset = SkinnedComp ? SkinnedComp->GetSkinnedAsset() : Cast<USkinnedAsset>(TargetMeshOrComponent);
		USkeletalMesh* SkelMesh = Cast<USkeletalMesh>(SkinnedAsset);

		if (!IsValid(SkinnedAsset))
		{
			Report.bPassed = false;
			Report.FailureCode = TEXT("SKIN_WEIGHT_INVALID_TARGET");
			Report.FailureCodes.Add(TEXT("SKIN_WEIGHT_INVALID_TARGET"));
			Report.SummaryLog = FString::Printf(
				TEXT("[AgentDataOptics — SkinWeightOptics] FAIL: Target '%s' is not a valid USkeletalMesh, USkinnedAsset, or USkinnedMeshComponent with an assigned SkinnedAsset."),
				*TargetMeshOrComponent->GetName());
			Report.SummaryJson = SerializeReportToJson(Report);
			return Report;
		}

		Report.TargetName = SkinnedComp ? SkinnedComp->GetName() : SkinnedAsset->GetName();

		const float SafeMinLeakW = FMath::IsFinite(Config.MinLeakWeight) ? FMath::Clamp(Config.MinLeakWeight, 0.01f, 0.95f) : 0.05f;
		const float SafeMaxStretch = FMath::IsFinite(Config.MaxAllowedEdgeStretchRatio) ? FMath::Clamp(Config.MaxAllowedEdgeStretchRatio, 1.05f, 10.0f) : 1.65f;
		const float SafeMaxDihedral = FMath::IsFinite(Config.MaxAllowedDihedralCreaseDeg) ? FMath::Clamp(Config.MaxAllowedDihedralCreaseDeg, 45.0f, 179.0f) : 115.0f;
		const float SafeSampleTimeSec = FMath::IsFinite(Config.SampleTimeSec) ? FMath::Max(0.0f, Config.SampleTimeSec) : 0.0f;
		const int32 SafeMaxFolded = FMath::Max(0, Config.MaxAllowedFoldedTriangles);
		const int32 StripRes = FMath::Clamp(Config.StripResolution, 256, 768);

		// 1. Analyze skeleton hierarchy, semantic regions, bone segments, and character axes.
		const FSkeletonAnalysis Sk = AnalyzeSkeleton(SkinnedAsset);
		Report.BoneCount = Sk.NumBones;

		// 2. Extract rest-pose positions, triangles, and skin weights (RenderData primary, FMeshDescription fallback for -NullRHI).
		const FExtractedSkinMesh Mesh = ExtractSkinMeshData(SkinnedAsset, SkinnedComp, FMath::Max(0, Config.ActiveLOD));
		if (!Mesh.bValid || Sk.NumBones <= 0)
		{
			Report.bPassed = false;
			Report.FailureCode = TEXT("SKIN_WEIGHT_UNREADABLE_DATA");
			Report.FailureCodes.Add(TEXT("SKIN_WEIGHT_UNREADABLE_DATA"));
			Report.SummaryLog = FString::Printf(
				TEXT("[AgentDataOptics — SkinWeightOptics] FAIL (%s): Could not read CPU-accessible LOD%d positions/indices/skin weights."),
				*Report.TargetName, FMath::Max(0, Config.ActiveLOD));
			Report.SummaryJson = SerializeReportToJson(Report);
			return Report;
		}

		Report.EvaluatedLod = Mesh.ActiveLOD;
		Report.TotalVertexCount = Mesh.RestPositions.Num();
		Report.TotalTriangleCount = Mesh.Indices.Num() / 3;
		Report.MaxInfluencesPerVertex = Mesh.MaxInfluencesObserved;

		// Build 27-neighbor welded vertex IDs so UV/sewing seams never trigger false dihedral creases.
		TArray<int32> VertToCanon;
		BuildCanonicalWeldedVertexIds(Mesh.RestPositions, Mesh.ValidVertexMask, VertToCanon);

		// 3. Stage A: Rest-Pose Geometry Audit (before any bone skinning or simulation!).
		TArray<bool> RestFoldedTris;
		Report.StageA_RestPose = EvaluateStageGeometry(
			TEXT("RestPose"),
			Mesh,
			Sk,
			VertToCanon,
			Mesh.RestPositions,
			/*OptionalLbsMats=*/nullptr,
			/*bIsRestStage=*/true,
			SafeMaxStretch,
			SafeMaxDihedral,
			/*OutPerVertStretch=*/nullptr,
			&RestFoldedTris,
			/*OutBonePairMaxStretch=*/nullptr);

		// 4. Static Skin-Weight Contamination Audit (unnormalized/zero weights + co-weighted cross-region leaks + 3D spatial host mismatch).
		struct FOffenderAccum
		{
			int32 HostBone = INDEX_NONE;
			int32 LeakedBone = INDEX_NONE;
			int32 Count = 0;
			float MaxW = 0.0f;
			double SumW = 0.0;
			FVector SumPos = FVector::ZeroVector;
		};
		TMap<uint64, FOffenderAccum> OffenderMap;
		TArray<FColor> LeakVertHighlight;
		LeakVertHighlight.Init(FColor(0, 0, 0, 0), Mesh.RestPositions.Num());

		// Collect structural limb bone indices for 3D cylindrical-enclosure spatial host checks (4b).
		// Unlike radius heuristics that break on wide skirts/capes OR 100%-overwritten limbs, 4b uses pure 3D differential
		// geometry: outward surface normals must face AWAY from the limb axis (Dot >= 0.25) across >= 3 of 4 azimuthal
		// quadrants around the limb segment, proving the contaminated surface physically wraps around that limb bone.
		TArray<int32> StructuralLimbBones;
		for (int32 b = 0; b < Sk.NumBones; ++b)
		{
			if (!Sk.bIsStructuralSegment[b]) continue;
			const EBodyRegion R = Sk.Regions[b];
			if (R == EBodyRegion::LeftLowerArmHand || R == EBodyRegion::RightLowerArmHand ||
				R == EBodyRegion::LeftUpperArm || R == EBodyRegion::RightUpperArm ||
				R == EBodyRegion::LeftLeg || R == EBodyRegion::RightLeg)
			{
				StructuralLimbBones.Add(b);
			}
		}

		struct FSpatialWrapCandidate
		{
			int32 VertIdx = INDEX_NONE;
			float Weight = 0.0f;
			FVector3f Pos = FVector3f::ZeroVector;
		};
		struct FSpatialWrapGroup
		{
			int32 HostBone = INDEX_NONE;
			int32 LeakedBone = INDEX_NONE;
			uint32 QuadrantMask = 0;
			TArray<FSpatialWrapCandidate> Candidates;
		};
		TMap<uint64, FSpatialWrapGroup> SpatialWrapGroups;

		for (int32 v = 0; v < Mesh.RestPositions.Num(); ++v)
		{
			if (!Mesh.ValidVertexMask[v])
			{
				continue;
			}
			const float WSum = Mesh.RawWeightSums[v];
			const bool bBadSum = (WSum < kWeightNormalizeLow || WSum > kWeightNormalizeHigh || Mesh.Influences[v].Num() == 0);
			if (bBadSum)
			{
				++Report.ZeroOrUnnormalizedVertexCount;
				LeakVertHighlight[v] = FColor(255, 225, 45, 235);
			}

			const auto& Infs = Mesh.Influences[v];
			if (Infs.Num() == 0)
			{
				continue;
			}

			const FVector3f& Pos = Mesh.RestPositions[v];
			const int32 DomBone = Infs[0].BoneIndex;

			// 4a. Check ALL co-weighted cross-region bone pairs (a < b, both weights >= SafeMinLeakW) so 3-bone
			//     bridge-mediated leaks (e.g. pelvis=0.50, thigh_l=0.25, thigh_r=0.25) are caught too!
			bool bFoundLeakOnVert = false;
			float VertWorstLeakW = 0.0f;
			for (int32 a = 0; a < Infs.Num(); ++a)
			{
				if (Infs[a].Weight < SafeMinLeakW)
				{
					continue;
				}
				const int32 BoneA = Infs[a].BoneIndex;
				for (int32 b = a + 1; b < Infs.Num(); ++b)
				{
					if (Infs[b].Weight < SafeMinLeakW)
					{
						continue;
					}
					const int32 BoneB = Infs[b].BoneIndex;
					if (!AreRegionsKinematicallyDisjoint(Sk, BoneA, BoneB, Pos))
					{
						continue;
					}
					// Determine which bone is spatially closer to this vertex (the true HostBone) vs which one leaked in!
					const float DistA = FMath::Sqrt(PointToSegmentDistSq(Pos, Sk.SegHead[BoneA], Sk.SegTail[BoneA]));
					const float DistB = FMath::Sqrt(PointToSegmentDistSq(Pos, Sk.SegHead[BoneB], Sk.SegTail[BoneB]));
					const int32 HostBone = (DistA <= DistB) ? BoneA : BoneB;
					const int32 LeakedBone = (HostBone == BoneA) ? BoneB : BoneA;
					const float LeakedW = (LeakedBone == BoneB) ? Infs[b].Weight : Infs[a].Weight;

					const uint64 PairKey = (static_cast<uint64>(static_cast<uint32>(HostBone)) << 32) | static_cast<uint64>(static_cast<uint32>(LeakedBone));
					FOffenderAccum& Acc = OffenderMap.FindOrAdd(PairKey);
					Acc.HostBone = HostBone;
					Acc.LeakedBone = LeakedBone;
					++Acc.Count;
					Acc.MaxW = FMath::Max(Acc.MaxW, LeakedW);
					Acc.SumW += static_cast<double>(LeakedW);
					Acc.SumPos += FVector(Pos);

					bFoundLeakOnVert = true;
					VertWorstLeakW = FMath::Max(VertWorstLeakW, LeakedW);
				}
			}

			// 4b. Collect 3D cylindrical-enclosure spatial host candidates (catches even 100%-overwritten sleeve/cuff
			//     vertices wrapping around a structural limb bone whose assigned dominant bone belongs to a disjoint region,
			//     without ever false-flagging adjacent arms-down ribcages, outer thighs, wide hoop skirts, capes, or
			//     legitimate pelvis-skinned Chaos Cloth skirts/dresses/robes!).
			if (!bFoundLeakOnVert && StructuralLimbBones.Num() > 0 && Sk.SegLenCm.IsValidIndex(DomBone) && !Pos.ContainsNaN())
			{
				const float DomDist = FMath::Sqrt(PointToSegmentDistSq(Pos, Sk.SegHead[DomBone], Sk.SegTail[DomBone]));
				const float MinScaleFloorCm = FMath::Max(Sk.CharacterHeightCm * 0.018f, 1.5f);
				const bool bHasVertNormal = (Mesh.RestVertexNormals.IsValidIndex(v) && !Mesh.RestVertexNormals[v].ContainsNaN() && Mesh.RestVertexNormals[v].SizeSquared() > 1.0e-4f);
				const FVector3f VertN = bHasVertNormal ? Mesh.RestVertexNormals[v].GetSafeNormal() : FVector3f::ZeroVector;
				const bool bDomIsPelvis = (DomBone == Sk.PelvisIdx) ||
					HasAnyToken(TokenizeBoneName(Sk.BoneNames[DomBone]), { TEXT("pelvis"), TEXT("hips"), TEXT("glute"), TEXT("butt") });

				int32 BestLimbBone = INDEX_NONE;
				float BestLimbDistSq = FLT_MAX;
				FVector3f BestSegVec = FVector3f::ZeroVector;
				FVector3f BestRadialDir = FVector3f::ZeroVector;

				// Evaluate disjointness, capsule radius, and outward-normal alignment INSIDE the limb loop so a closer
				// adjacent hanging hand (whose normal test fails) can never shadow a genuinely overwritten thigh/limb!
				for (int32 LB : StructuralLimbBones)
				{
					if (!FMath::IsFinite(DomDist))
					{
						break;
					}
					// Pelvis-weighted long skirts/dresses/robes legitimately hang around the calves/feet for Chaos Cloth;
					// only co-weighted pelvis+calf tearing (4a) is a leak on pelvis-to-leg skirts.
					if (bDomIsPelvis && (Sk.Regions[LB] == EBodyRegion::LeftLeg || Sk.Regions[LB] == EBodyRegion::RightLeg))
					{
						continue;
					}
					float SegT = 0.0f;
					const float DSq = PointToSegmentDistSq(Pos, Sk.SegHead[LB], Sk.SegTail[LB], &SegT);
					if (!FMath::IsFinite(DSq) || !FMath::IsFinite(SegT) || SegT < 0.15f || SegT > 0.95f || DSq >= BestLimbDistSq)
					{
						continue;
					}
					const float LimbMaxRadius = FMath::Max(
						FMath::Min(Sk.SegLenCm[LB] * 0.32f, Sk.CharacterHeightCm * 0.075f),
						MinScaleFloorCm);
					if (DSq > LimbMaxRadius * LimbMaxRadius || DSq <= 1.0e-6f)
					{
						continue;
					}
					const float LimbDist = FMath::Sqrt(DSq);
					if (LimbDist >= DomDist * 0.45f)
					{
						continue;
					}
					if (!AreRegionsKinematicallyDisjoint(Sk, LB, DomBone, Pos))
					{
						continue;
					}
					const FVector3f SegVec = Sk.SegTail[LB] - Sk.SegHead[LB];
					const FVector3f Closest = Sk.SegHead[LB] + SegVec * SegT;
					const FVector3f RadialDir = (Pos - Closest) / LimbDist;
					// Reject adjacent torso/thigh/skirt walls whose outward normal points TOWARD the limb bone (Dot < 0).
					if (bHasVertNormal && FVector3f::DotProduct(VertN, RadialDir) < 0.25f)
					{
						continue;
					}
					BestLimbDistSq = DSq;
					BestLimbBone = LB;
					BestSegVec = SegVec;
					BestRadialDir = RadialDir;
				}

				if (BestLimbBone != INDEX_NONE)
				{
					const FVector3f SegAxis = BestSegVec.GetSafeNormal();
					const FVector3f RefPerp = (FMath::Abs(SegAxis.Z) < 0.9f) ? FVector3f(0.0f, 0.0f, 1.0f) : FVector3f(1.0f, 0.0f, 0.0f);
					const FVector3f AxisU = FVector3f::CrossProduct(RefPerp, SegAxis).GetSafeNormal();
					const FVector3f AxisV = FVector3f::CrossProduct(SegAxis, AxisU).GetSafeNormal();
					const float Ang = FMath::Atan2(FVector3f::DotProduct(BestRadialDir, AxisV), FVector3f::DotProduct(BestRadialDir, AxisU));
					const int32 Quad = FMath::Clamp(FMath::FloorToInt((Ang + PI) * (2.0f / PI)), 0, 3);

					const uint64 PairKey = (static_cast<uint64>(static_cast<uint32>(BestLimbBone)) << 32) | static_cast<uint64>(static_cast<uint32>(DomBone));
					FSpatialWrapGroup& Grp = SpatialWrapGroups.FindOrAdd(PairKey);
					Grp.HostBone = BestLimbBone;
					Grp.LeakedBone = DomBone;
					Grp.QuadrantMask |= (1u << static_cast<uint32>(Quad));
					Grp.Candidates.Add({ v, Infs[0].Weight, Pos });
				}
			}

			if (bFoundLeakOnVert)
			{
				++Report.CrossRegionLeakVertexCount;
				Report.MaxLeakedCrossRegionWeight = FMath::Max(Report.MaxLeakedCrossRegionWeight, VertWorstLeakW);
				const uint8 Alpha = static_cast<uint8>(FMath::Clamp(FMath::RoundToInt32(140.0 + 115.0 * static_cast<double>(VertWorstLeakW)), 140, 255));
				LeakVertHighlight[v] = FColor(255, 35, 210, Alpha);
			}
		}

		// Finalize 4b cylindrical-enclosure spatial host mismatches: promote groups wrapping >= 3 of 4 azimuthal
		// quadrants around the host limb bone (full ring/limb 100% overwrites). Partial (< 3 quadrant) hard-boundary
		// overwrites intentionally rely on Stage B pose-tearing checks rather than static mesh-edge heuristics so
		// clean welded torso/cape/robe seams sewn to sleeves or trousers never false-fail.
		for (const auto& Pair : SpatialWrapGroups)
		{
			const FSpatialWrapGroup& Grp = Pair.Value;
			if (FMath::CountBits(Grp.QuadrantMask) < 3)
			{
				continue;
			}
			FOffenderAccum& Acc = OffenderMap.FindOrAdd(Pair.Key);
			Acc.HostBone = Grp.HostBone;
			Acc.LeakedBone = Grp.LeakedBone;
			for (const FSpatialWrapCandidate& C : Grp.Candidates)
			{
				++Acc.Count;
				Acc.MaxW = FMath::Max(Acc.MaxW, C.Weight);
				Acc.SumW += static_cast<double>(C.Weight);
				Acc.SumPos += FVector(C.Pos);
				++Report.CrossRegionLeakVertexCount;
				Report.MaxLeakedCrossRegionWeight = FMath::Max(Report.MaxLeakedCrossRegionWeight, C.Weight);
				const uint8 Alpha = static_cast<uint8>(FMath::Clamp(FMath::RoundToInt32(140.0 + 115.0 * static_cast<double>(C.Weight)), 140, 255));
				LeakVertHighlight[C.VertIdx] = FColor(255, 35, 210, Alpha);
			}
		}

		// 5. Stage B: Pure CPU LBS Evaluation (Live component pose, optional explicit animation, and/or synthetic stress poses).
		TArray<FNamedPoseMatrices> CandidatePoses;

		// 5a. Live component pose (when a live USkinnedMeshComponent is provided and already posed).
		//     UE 5.9 SkinnedMeshComponent.cpp:4457 & SkeletalRender.cpp:424 require non-null RenderData, valid LOD index,
		//     and non-empty RefBasesInvMatrix; and GetCurrentRefToLocalMatrices returns GetRawBoneNum() entries (excluding Virtual Bones).
		bool bHasLiveComponentRefToLocals = false;
		TArray<FMatrix44f> LiveRefToLocals;
		if (SkinnedComp)
		{
			const FSkeletalMeshRenderData* CompRD = SkinnedComp->GetSkeletalMeshRenderData();
			if (CompRD && CompRD->LODRenderData.IsValidIndex(Mesh.ActiveLOD) && SkinnedAsset->GetRefBasesInvMatrix().Num() > 0)
			{
				SkinnedComp->GetCurrentRefToLocalMatrices(LiveRefToLocals, Mesh.ActiveLOD);
				if (LiveRefToLocals.Num() >= Sk.NumRawBones && LiveRefToLocals.Num() > 0)
				{
					if (LiveRefToLocals.Num() < Sk.NumBones)
					{
						// Matches UE 5.9 SkeletalRender.cpp:443-475,566 (UpdateRefToLocalMatricesInner):
						// LeaderPoseComponent followers evaluate directly in the leader's component-space bone frame
						// multiplied by the follower's RefBasesInv.
						const int32 OldNum = LiveRefToLocals.Num();
						LiveRefToLocals.SetNum(Sk.NumBones);
						const USkinnedMeshComponent* LeaderComp = SkinnedComp->LeaderPoseComponent.Get();
						const TArray<int32>& LeaderBoneMap = SkinnedComp->GetLeaderBoneMap();
						const bool bUseLeader = (LeaderComp != nullptr && LeaderBoneMap.Num() == Sk.NumBones);
						const TArray<FTransform>& LiveCompCS = bUseLeader
							? LeaderComp->GetComponentSpaceTransforms()
							: SkinnedComp->GetComponentSpaceTransforms();
						for (int32 vb = OldNum; vb < Sk.NumBones; ++vb)
						{
							const int32 SrcIdx = bUseLeader ? LeaderBoneMap[vb] : vb;
							if (LiveCompCS.IsValidIndex(SrcIdx))
							{
								LiveRefToLocals[vb] = Sk.RefBasesInv[vb] * FMatrix44f(LiveCompCS[SrcIdx].ToMatrixWithScale());
							}
							else if (Sk.ParentIndices.IsValidIndex(vb) && Sk.ParentIndices[vb] != INDEX_NONE && Sk.ParentIndices[vb] < vb)
							{
								LiveRefToLocals[vb] = LiveRefToLocals[Sk.ParentIndices[vb]];
							}
							else
							{
								LiveRefToLocals[vb] = FMatrix44f::Identity;
							}
						}
					}
					bHasLiveComponentRefToLocals = true;
					FNamedPoseMatrices LiveP;
					LiveP.Name = TEXT("LiveComponentPose");
					LiveP.RefToLocals = LiveRefToLocals;
					CandidatePoses.Add(MoveTemp(LiveP));

					// Audit live posed parent-vs-helper/leaf bone scale divergence in mesh-space RefToLocal matrices
					// (e.g. clavicle_l 0.773x vs unscaled child clavicle_out_l 1.00x causing accordion skin buckling across co-weighted vertices,
					// while non-unit DCC BindPose bone scales or 90-deg rotated helper local axes evaluate to 1.00x in LiveRefToLocals!).
					if (LiveRefToLocals.Num() == Sk.NumBones)
					{
						TSet<uint64> CoWeightedParentChild;
						for (int32 v = 0; v < Mesh.RestPositions.Num(); ++v)
						{
							if (!Mesh.ValidVertexMask[v] || !Mesh.Influences.IsValidIndex(v)) continue;
							const auto& VertInfs = Mesh.Influences[v];
							for (int32 a = 0; a < VertInfs.Num(); ++a)
							{
								const float WA = VertInfs[a].Weight;
								const int32 BA = VertInfs[a].BoneIndex;
								if (WA < 0.05f || !Sk.ParentIndices.IsValidIndex(BA)) continue;
								for (int32 b = a + 1; b < VertInfs.Num(); ++b)
								{
									const float WB = VertInfs[b].Weight;
									const int32 BB = VertInfs[b].BoneIndex;
									if (WB < 0.05f || !Sk.ParentIndices.IsValidIndex(BB)) continue;
									if (Sk.ParentIndices[BA] == BB)
									{
										CoWeightedParentChild.Add((static_cast<uint64>(static_cast<uint32>(BB)) << 32) | static_cast<uint32>(BA));
									}
									else if (Sk.ParentIndices[BB] == BA)
									{
										CoWeightedParentChild.Add((static_cast<uint64>(static_cast<uint32>(BA)) << 32) | static_cast<uint32>(BB));
									}
								}
							}
						}

						for (const uint64 PairKey : CoWeightedParentChild)
						{
							const int32 ParentIdx = static_cast<int32>(PairKey >> 32);
							const int32 ChildIdx = static_cast<int32>(PairKey & 0xFFFFFFFFu);
							if (!LiveRefToLocals.IsValidIndex(ParentIdx) || !LiveRefToLocals.IsValidIndex(ChildIdx)) continue;
							const FVector SP = FVector(LiveRefToLocals[ParentIdx].GetScaleVector()).GetAbs();
							const FVector SC = FVector(LiveRefToLocals[ChildIdx].GetScaleVector()).GetAbs();
							if (!SP.ContainsNaN() && !SC.ContainsNaN() && SP.GetMin() > 1.0e-3 && SC.GetMin() > 1.0e-3)
							{
								const float RatioX = static_cast<float>(FMath::Max(SP.X / SC.X, SC.X / SP.X));
								const float RatioY = static_cast<float>(FMath::Max(SP.Y / SC.Y, SC.Y / SP.Y));
								const float RatioZ = static_cast<float>(FMath::Max(SP.Z / SC.Z, SC.Z / SP.Z));
								const float Div = FMath::Max3(RatioX, RatioY, RatioZ) - 1.0f;
								if (Div > Report.MaxHelperBoneScaleDivergence)
								{
									Report.MaxHelperBoneScaleDivergence = Div;
									Report.WorstHelperBoneScalePair = FString::Printf(
										TEXT("%s->%s(%.2fx vs %.2fx)"),
										*Sk.BoneNames[ParentIdx].ToString(),
										*Sk.BoneNames[ChildIdx].ToString(),
										SP.GetMax(),
										SC.GetMax());
								}
								if (Div > 0.14f)
								{
									++Report.HelperBoneScaleBuckleCount;
								}
							}
						}
					}
				}
			}
		}

		// 5b. Optional explicit animation asset evaluated non-destructively on CPU.
		if (OptionalAnimationAsset && SkelMesh)
		{
			FNamedPoseMatrices AnimP;
			if (TryEvaluateAnimationPoseMatrices(SkelMesh, Sk, OptionalAnimationAsset, SafeSampleTimeSec, AnimP))
			{
				CandidatePoses.Add(MoveTemp(AnimP));
			}
		}

		// 5c. Built-in skeleton-derived synthetic stress poses (ArmsDown_Idle, ArmsOverhead, Stride).
		if (Config.bRunSyntheticStressPoses)
		{
			BuildSyntheticStressPoses(Sk, CandidatePoses);
		}

		// If no pose could be built (e.g. single-bone rig with no animation), still evaluate identity pose cleanly.
		if (CandidatePoses.Num() == 0)
		{
			FNamedPoseMatrices IdP;
			IdP.Name = TEXT("BindPose");
			IdP.RefToLocals.Init(FMatrix44f::Identity, Sk.NumBones);
			CandidatePoses.Add(MoveTemp(IdP));
		}

		TArray<FVector3f> WorstPosedPositions = Mesh.RestPositions;
		TArray<float> WorstPosedVertStretch;
		TArray<bool> WorstPosedFoldedTris;
		FDeformationStageMetrics LiveLbsStageMetrics;
		TMap<TPair<int32, int32>, float> AllBonePairMaxStretch;
		float BestStageBSeverity = -1.0f;

		for (int32 PoseIdx = 0; PoseIdx < CandidatePoses.Num(); ++PoseIdx)
		{
			const FNamedPoseMatrices& Pose = CandidatePoses[PoseIdx];
			Report.EvaluatedPoseNames.Add(Pose.Name);

			TArray<FVector3f> PosedPos;
			TArray<FMatrix44f> PerVertMats;
			ComputeCpuLbsPose(Mesh, Pose.RefToLocals, PosedPos, &PerVertMats);

			TArray<float> PoseStretch;
			TArray<bool> PoseFolded;
			const FDeformationStageMetrics Metrics = EvaluateStageGeometry(
				FString::Printf(TEXT("PosedLBS:%s"), *Pose.Name),
				Mesh,
				Sk,
				VertToCanon,
				PosedPos,
				&PerVertMats,
				/*bIsRestStage=*/false,
				SafeMaxStretch,
				SafeMaxDihedral,
				&PoseStretch,
				&PoseFolded,
				&AllBonePairMaxStretch);

			if (bHasLiveComponentRefToLocals && PoseIdx == 0)
			{
				LiveLbsStageMetrics = Metrics;
			}

			const int32 PoseFoldDelta = FMath::Max(0, Metrics.FoldedOrInvertedTriangleCount - Report.StageA_RestPose.FoldedOrInvertedTriangleCount);
			const int32 PoseCreaseDelta = FMath::Max(0, Metrics.SharpCreaseEdgeCount - Report.StageA_RestPose.SharpCreaseEdgeCount);
			const bool bPoseFailsStageB =
				(PoseFoldDelta > SafeMaxFolded) ||
				(Metrics.MaxEdgeStretchRatio > SafeMaxStretch && Metrics.StretchedEdgeCount > 0) ||
				(Metrics.MaxDihedralCreaseDeg > SafeMaxDihedral && PoseCreaseDelta > 4);

			const float Severity =
				(bPoseFailsStageB ? 10000.0f : 0.0f) +
				static_cast<float>(PoseFoldDelta) * 10.0f +
				FMath::Max(0.0f, Metrics.MaxEdgeStretchRatio - 1.0f) * 5.0f +
				static_cast<float>(Metrics.StretchedEdgeCount) * 0.25f +
				static_cast<float>(PoseCreaseDelta) * 0.20f;

			if (Severity > BestStageBSeverity)
			{
				BestStageBSeverity = Severity;
				Report.StageB_PosedLbs = Metrics;
				WorstPosedPositions = MoveTemp(PosedPos);
				WorstPosedVertStretch = MoveTemp(PoseStretch);
				WorstPosedFoldedTris = MoveTemp(PoseFolded);
			}
		}

		// Finalize TopBonePairOffenders (merging pose-strain verification from Stage B).
		TArray<FSkinWeightLeakOffender> Offenders;
		Offenders.Reserve(OffenderMap.Num());
		for (const TPair<uint64, FOffenderAccum>& Pair : OffenderMap)
		{
			const FOffenderAccum& Acc = Pair.Value;
			if (!Sk.BoneNames.IsValidIndex(Acc.HostBone) || !Sk.BoneNames.IsValidIndex(Acc.LeakedBone))
			{
				continue;
			}
			FSkinWeightLeakOffender Entry;
			Entry.HostBoneName = Sk.BoneNames[Acc.HostBone].ToString();
			Entry.HostRegion = BodyRegionToString(Sk.Regions[Acc.HostBone]);
			Entry.LeakedBoneName = Sk.BoneNames[Acc.LeakedBone].ToString();
			Entry.LeakedRegion = BodyRegionToString(Sk.Regions[Acc.LeakedBone]);
			Entry.AffectedVertexCount = Acc.Count;
			Entry.MaxLeakedWeight = Acc.MaxW;
			Entry.MeanLeakedWeight = (Acc.Count > 0) ? static_cast<float>(Acc.SumW / static_cast<double>(Acc.Count)) : 0.0f;
			Entry.CentroidCm = (Acc.Count > 0) ? (Acc.SumPos / static_cast<double>(Acc.Count)) : FVector::ZeroVector;
			const TPair<int32, int32> StretchKey(FMath::Min(Acc.HostBone, Acc.LeakedBone), FMath::Max(Acc.HostBone, Acc.LeakedBone));
			if (const float* PeakStr = AllBonePairMaxStretch.Find(StretchKey))
			{
				Entry.PeakPoseStretchRatio = *PeakStr;
				Entry.bVerifiedByPoseStrain = (*PeakStr > SafeMaxStretch);
			}
			Offenders.Add(MoveTemp(Entry));
		}
		Offenders.Sort([](const FSkinWeightLeakOffender& A, const FSkinWeightLeakOffender& B)
		{
			if (A.bVerifiedByPoseStrain != B.bVerifiedByPoseStrain)
			{
				return A.bVerifiedByPoseStrain;
			}
			if (A.AffectedVertexCount != B.AffectedVertexCount)
			{
				return A.AffectedVertexCount > B.AffectedVertexCount;
			}
			return A.MaxLeakedWeight > B.MaxLeakedWeight;
		});
		const int32 MaxOffenders = 16;
		for (int32 i = 0; i < FMath::Min(MaxOffenders, Offenders.Num()); ++i)
		{
			Report.TopBonePairOffenders.Add(MoveTemp(Offenders[i]));
		}

		// 6. Stage C: Live GPU SkinCache / Chaos Cloth / MeshDeformer / MorphTarget evaluation (when a live component is supplied).
		TArray<FVector3f> StageCLocalPositions;
		TArray<float> StageCVertStretch;
		TArray<bool> StageCFoldedTris;
		bool bLiveFromGpuVram = false;
		bool bActiveGpuDeformerOnLod = false;
		bool bEvaluatedCpuPreDeformer = false;
		bool bLiveCpuWithoutDeformerSpike = false;
		if (SkinnedComp && Mesh.bVerticesInRenderOrder)
		{
			TWeakObjectPtr<USkinnedMeshComponent> WeakSkinned(SkinnedComp);
			// Save raw ForcedLodModel (bypassing r.ForceLOD CVar) + MinLod + PredictedLOD so switching LODs for Stage C
			// never permanently stamps GSkeletalMeshForceLOD onto the component and genuinely activates Mesh.ActiveLOD on GPU.
			const int32 OrigRawForcedLod = GetRawForcedLodModel(SkinnedComp);
			const int32 OrigPredictedLod = SkinnedComp->GetPredictedLODLevel();
			const bool bOrigOverrideMinLod = SkinnedComp->bOverrideMinLod;
			const int32 OrigMinLodModel = SkinnedComp->MinLodModel;
			const int32 DesiredForcedLod = Mesh.ActiveLOD + 1;
			const bool bTemporarilyForcedLod = (OrigRawForcedLod != DesiredForcedLod) || (OrigPredictedLod != Mesh.ActiveLOD);
			if (bTemporarilyForcedLod)
			{
				SkinnedComp->bOverrideMinLod = true;
				SkinnedComp->MinLodModel = 0;
				SkinnedComp->SetForcedLOD(DesiredForcedLod);
				SkinnedComp->SetPredictedLODLevel(Mesh.ActiveLOD);
				SkinnedComp->UpdateLODStatus();
				if (SkinnedComp->IsRegistered())
				{
					SkinnedComp->RecreateRenderState_Concurrent();
				}
			}
			ON_SCOPE_EXIT
			{
				if (bTemporarilyForcedLod && WeakSkinned.IsValid())
				{
					WeakSkinned->SetForcedLOD(OrigRawForcedLod);
					WeakSkinned->bOverrideMinLod = bOrigOverrideMinLod;
					WeakSkinned->MinLodModel = OrigMinLodModel;
					WeakSkinned->SetPredictedLODLevel(OrigPredictedLod);
					WeakSkinned->UpdateLODStatus();
					if (WeakSkinned->IsRegistered())
					{
						WeakSkinned->RecreateRenderState_Concurrent();
					}
				}
			};

			FActualGpuMeshReadbackData LiveGeom;
			bool bGotLiveGeom = false;
			bActiveGpuDeformerOnLod = (SkinnedComp->GetMeshDeformerInstanceForLOD(Mesh.ActiveLOD) != nullptr) ||
				SkinnedComp->HasMeshDeformer(Mesh.ActiveLOD);

			if (Report.bUsedHardwareRhi && SkinnedComp->GetWorld() != nullptr && SkinnedComp->IsRegistered())
			{
				// Dispatch companion Body and Face FGPUSkinCache strictly BEFORE SkinnedComp so any active
				// GPU UMeshDeformer / FSceneViewExtension reading Body VRAM sees current-frame geometry!
				USkinnedMeshComponent* PreBody = FindCompanionBodySkinnedComponent(SkinnedComp);
				USkinnedMeshComponent* PreFace = PreBody ? FindCompanionFaceSkinnedComponent(PreBody) : FindCompanionFaceSkinnedComponent(SkinnedComp);
				FCaptureSession Session(SkinnedComp->GetWorld(), 256, /*bInEnableHardwareRhi=*/true);
				TArray<UPrimitiveComponent*> Comps;
				if (IsValid(PreBody) && PreBody != SkinnedComp) Comps.AddUnique(PreBody);
				if (IsValid(PreFace) && PreFace != SkinnedComp) Comps.AddUnique(PreFace);
				Comps.AddUnique(SkinnedComp);
				SortComponentsBodyFaceFirst(Comps);
				Session.PrepareFrameForComponents(Comps);
				for (UPrimitiveComponent* PreComp : Comps)
				{
					if (IsValid(PreComp) && PreComp != SkinnedComp)
					{
						(void)Session.GetOrReadGeometry(PreComp);
					}
				}
				if (WeakSkinned.IsValid())
				{
					if (const FActualGpuMeshReadbackData* GpuPtr = Session.GetOrReadGeometry(WeakSkinned.Get()))
					{
						LiveGeom = *GpuPtr;
						bGotLiveGeom = true;
						bLiveFromGpuVram = GpuPtr->bReadFromGpuVram;
					}
				}
			}
			else if (SkinnedComp->IsRegistered())
			{
				bGotLiveGeom = ExtractActualWorldGeometryForPrimitive(SkinnedComp, LiveGeom);
				bLiveFromGpuVram = LiveGeom.bReadFromGpuVram;
			}

			if (bGotLiveGeom && WeakSkinned.IsValid() && LiveGeom.WorldPositions.Num() == Mesh.RestPositions.Num() && LiveGeom.ActiveLOD == Mesh.ActiveLOD)
			{
				// Use exact matrix inverse so non-uniform or negative component scale un-mirrors cleanly into local space;
				// skip Stage C cleanly if component transform is singular (zero scale) rather than falling back to Identity.
				const FMatrix CompToWorldMat = WeakSkinned->GetComponentTransform().ToMatrixWithScale();
				const bool bValidInvMat = FMath::IsFinite(CompToWorldMat.Determinant()) && FMath::Abs(CompToWorldMat.Determinant()) > 1.0e-12;
				if (bValidInvMat)
				{
					const FMatrix InvCompMat = CompToWorldMat.Inverse();
					StageCLocalPositions.SetNumUninitialized(Mesh.RestPositions.Num());
					for (int32 v = 0; v < Mesh.RestPositions.Num(); ++v)
					{
						const FVector& WP = LiveGeom.WorldPositions[v];
						if (!FMath::IsFinite(WP.X) || !FMath::IsFinite(WP.Y) || !FMath::IsFinite(WP.Z))
						{
							StageCLocalPositions[v] = FVector3f(NAN, NAN, NAN);
						}
						else
						{
							const FVector4 LocalPos4 = InvCompMat.TransformPosition(WP);
							StageCLocalPositions[v] = FVector3f(
								static_cast<float>(LocalPos4.X),
								static_cast<float>(LocalPos4.Y),
								static_cast<float>(LocalPos4.Z));
						}
					}

					TArray<FMatrix44f> LivePerVertMats;
					if (bHasLiveComponentRefToLocals)
					{
						TArray<FVector3f> UnusedLbsPos;
						ComputeCpuLbsPose(Mesh, LiveRefToLocals, UnusedLbsPos, &LivePerVertMats);
					}

					Report.StageC_LiveGpuOrSim = EvaluateStageGeometry(
						bLiveFromGpuVram
							? (bActiveGpuDeformerOnLod ? TEXT("LiveGPU_VRAM_MeshDeformer") : TEXT("LiveGPU_VRAM"))
							: TEXT("LiveComponent_CPU"),
						Mesh,
						Sk,
						VertToCanon,
						StageCLocalPositions,
						(LivePerVertMats.Num() == Mesh.RestPositions.Num()) ? &LivePerVertMats : nullptr,
						/*bIsRestStage=*/false,
						SafeMaxStretch,
						SafeMaxDihedral,
						&StageCVertStretch,
						&StageCFoldedTris,
						/*OutBonePairMaxStretch=*/nullptr);

					// When an active GPU UMeshDeformer runs on this LOD, also evaluate pre-deformer CPU cloth/morph
					// geometry so Stage C distinguishes STAGE_C_GPU_MESH_DEFORMER from STAGE_C_CHAOS_CLOTH!
					if (bLiveFromGpuVram && bActiveGpuDeformerOnLod && WeakSkinned.IsValid())
					{
						FActualGpuMeshReadbackData CpuPreDeformer;
						if (ExtractActualWorldGeometryForPrimitive(WeakSkinned.Get(), CpuPreDeformer) &&
							CpuPreDeformer.ActiveLOD == Mesh.ActiveLOD &&
							CpuPreDeformer.WorldPositions.Num() == Mesh.RestPositions.Num())
						{
							bEvaluatedCpuPreDeformer = true;
							TArray<FVector3f> CpuLocalPos;
							CpuLocalPos.SetNumUninitialized(Mesh.RestPositions.Num());
							for (int32 v = 0; v < Mesh.RestPositions.Num(); ++v)
							{
								const FVector& WP = CpuPreDeformer.WorldPositions[v];
								if (!FMath::IsFinite(WP.X) || !FMath::IsFinite(WP.Y) || !FMath::IsFinite(WP.Z))
								{
									CpuLocalPos[v] = FVector3f(NAN, NAN, NAN);
								}
								else
								{
									const FVector4 LocalPos4 = InvCompMat.TransformPosition(WP);
									CpuLocalPos[v] = FVector3f(
										static_cast<float>(LocalPos4.X),
										static_cast<float>(LocalPos4.Y),
										static_cast<float>(LocalPos4.Z));
								}
							}
							const FDeformationStageMetrics CpuMetrics = EvaluateStageGeometry(
								TEXT("PreDeformer_CPU"),
								Mesh,
								Sk,
								VertToCanon,
								CpuLocalPos,
								(LivePerVertMats.Num() == Mesh.RestPositions.Num()) ? &LivePerVertMats : nullptr,
								/*bIsRestStage=*/false,
								SafeMaxStretch,
								SafeMaxDihedral,
								nullptr,
								nullptr,
								nullptr);
							const FDeformationStageMetrics& BaseLbsRef = LiveLbsStageMetrics.bEvaluated ? LiveLbsStageMetrics : Report.StageA_RestPose;
							const int32 CpuFoldDelta = FMath::Max(0, CpuMetrics.FoldedOrInvertedTriangleCount -
								FMath::Max(Report.StageA_RestPose.FoldedOrInvertedTriangleCount, BaseLbsRef.FoldedOrInvertedTriangleCount));
							bLiveCpuWithoutDeformerSpike =
								(CpuFoldDelta > SafeMaxFolded) ||
								(CpuMetrics.MaxEdgeStretchRatio > FMath::Max(SafeMaxStretch, BaseLbsRef.MaxEdgeStretchRatio + 0.15f) && CpuMetrics.StretchedEdgeCount > 0) ||
								(CpuMetrics.MaxDihedralCreaseDeg > SafeMaxDihedral &&
								 CpuMetrics.SharpCreaseEdgeCount > FMath::Max(Report.StageA_RestPose.SharpCreaseEdgeCount, BaseLbsRef.SharpCreaseEdgeCount) + 4);
						}
					}
				}
			}
		}

		// 7. Determine failure codes & deterministic 3-stage root-cause attribution (Stage A -> Stage B -> Stage C).
		auto AddCode = [&Report](const TCHAR* Code)
		{
			const FString S(Code);
			if (!Report.FailureCodes.Contains(S))
			{
				Report.FailureCodes.Add(S);
			}
		};

		const bool bStageABad =
			(Report.StageA_RestPose.FoldedOrInvertedTriangleCount > SafeMaxFolded) ||
			(Report.StageA_RestPose.MaxDihedralCreaseDeg > SafeMaxDihedral && Report.StageA_RestPose.SharpCreaseEdgeCount >= 4);

		const bool bUnnormBad = (Report.ZeroOrUnnormalizedVertexCount > 0);
		const bool bLeakBad = (Report.CrossRegionLeakVertexCount > 0);
		const bool bHelperScaleBad = (Report.HelperBoneScaleBuckleCount > 0);

		const int32 StageBFoldDelta = FMath::Max(0, Report.StageB_PosedLbs.FoldedOrInvertedTriangleCount - Report.StageA_RestPose.FoldedOrInvertedTriangleCount);
		const bool bStageBSpike =
			(StageBFoldDelta > SafeMaxFolded) ||
			(Report.StageB_PosedLbs.MaxEdgeStretchRatio > SafeMaxStretch && Report.StageB_PosedLbs.StretchedEdgeCount > 0) ||
			(Report.StageB_PosedLbs.MaxDihedralCreaseDeg > SafeMaxDihedral &&
			 Report.StageB_PosedLbs.SharpCreaseEdgeCount > Report.StageA_RestPose.SharpCreaseEdgeCount + 4);

		// Compare Stage C against Stage B in the EXACT same live component pose (LiveLbsStageMetrics) when available
		// so unrelated synthetic poses (e.g. ArmsOverhead) never mask a live MorphTarget / Chaos Cloth / Deformer spike!
		const FDeformationStageMetrics& StageCBaselineLbs = LiveLbsStageMetrics.bEvaluated ? LiveLbsStageMetrics : Report.StageA_RestPose;
		const int32 StageCFoldDelta = Report.StageC_LiveGpuOrSim.bEvaluated
			? FMath::Max(0, Report.StageC_LiveGpuOrSim.FoldedOrInvertedTriangleCount -
				FMath::Max(Report.StageA_RestPose.FoldedOrInvertedTriangleCount, StageCBaselineLbs.FoldedOrInvertedTriangleCount))
			: 0;
		const bool bStageCSpike = Report.StageC_LiveGpuOrSim.bEvaluated && (
			(StageCFoldDelta > SafeMaxFolded) ||
			(Report.StageC_LiveGpuOrSim.MaxEdgeStretchRatio > FMath::Max(SafeMaxStretch, StageCBaselineLbs.MaxEdgeStretchRatio + 0.15f) &&
			 Report.StageC_LiveGpuOrSim.StretchedEdgeCount > 0) ||
			(Report.StageC_LiveGpuOrSim.MaxDihedralCreaseDeg > SafeMaxDihedral &&
			 Report.StageC_LiveGpuOrSim.SharpCreaseEdgeCount > FMath::Max(Report.StageA_RestPose.SharpCreaseEdgeCount, StageCBaselineLbs.SharpCreaseEdgeCount) + 4));

		if (bStageABad) AddCode(TEXT("STAGE_A_REST_POSE_DEFECT"));
		if (bUnnormBad) AddCode(TEXT("SKIN_WEIGHT_UNNORMALIZED_OR_ZERO"));
		if (bLeakBad) AddCode(TEXT("SKIN_WEIGHT_CROSS_REGION_LEAK"));
		if (bHelperScaleBad) AddCode(TEXT("SKIN_WEIGHT_HELPER_BONE_SCALE_BUCKLE"));
		if (bStageBSpike) AddCode(TEXT("STAGE_B_LBS_FOLD_OR_STRETCH_SPIKE"));
		if (bStageCSpike)
		{
			AddCode(TEXT("STAGE_C_SIM_OR_DEFORMER_FOLD_OR_STRETCH_SPIKE"));
			if (bStageCSpike && bActiveGpuDeformerOnLod && bLiveFromGpuVram && bEvaluatedCpuPreDeformer && Report.StageC_LiveGpuOrSim.bEvaluated)
			{
				Report.StageC_LiveGpuOrSim.StageLabel = bLiveCpuWithoutDeformerSpike
					? TEXT("LiveGPU_VRAM_ClothOrMorphPreDeformer")
					: TEXT("LiveGPU_VRAM_GpuMeshDeformerOnly");
			}
		}

		if (Report.FailureCodes.Num() == 0)
		{
			Report.bPassed = true;
			Report.PrimaryDefectStage = TEXT("CLEAN");
			Report.FailureCode = TEXT("NONE");
		}
		else
		{
			Report.bPassed = false;
			Report.FailureCode = Report.FailureCodes[0];
			if (bStageABad)
			{
				Report.PrimaryDefectStage = TEXT("STAGE_A_REST_POSE");
			}
			else if (bUnnormBad || bLeakBad || bHelperScaleBad || bStageBSpike)
			{
				Report.PrimaryDefectStage = TEXT("STAGE_B_LBS_SKIN_WEIGHTS");
			}
			else
			{
				Report.PrimaryDefectStage = TEXT("STAGE_C_CLOTH_OR_DEFORMER");
			}
		}

		// 8. Render optional 4-panel orthographic diagnostic strip PNG (works in BOTH Live GPU and -NullRHI!).
		if (!Config.OptionalDiagnosticStripPngPath.IsEmpty())
		{
			const bool bShowStageCInPanel2 =
				(Report.PrimaryDefectStage == TEXT("STAGE_C_CLOTH_OR_DEFORMER")) &&
				(StageCLocalPositions.Num() == Mesh.RestPositions.Num());
			const TArray<FVector3f>& Panel2Positions = bShowStageCInPanel2 ? StageCLocalPositions : WorstPosedPositions;
			const TArray<float>& Panel2Stretch = bShowStageCInPanel2 ? StageCVertStretch : WorstPosedVertStretch;
			const TArray<bool>& Panel2Folded = bShowStageCInPanel2 ? StageCFoldedTris : WorstPosedFoldedTris;

			FBox3f SharedBounds(ForceInit);
			for (int32 v = 0; v < Mesh.RestPositions.Num(); ++v)
			{
				if (!Mesh.ValidVertexMask[v]) continue;
				if (!Mesh.RestPositions[v].ContainsNaN() && Mesh.RestPositions[v].GetAbsMax() < kMaxReasonableCoordCm)
				{
					SharedBounds += Mesh.RestPositions[v];
				}
				if (Panel2Positions.IsValidIndex(v) && !Panel2Positions[v].ContainsNaN() && Panel2Positions[v].GetAbsMax() < kMaxReasonableCoordCm)
				{
					SharedBounds += Panel2Positions[v];
				}
			}

			TArray<FColor> PosedStretchHighlight;
			PosedStretchHighlight.Init(FColor(0, 0, 0, 0), Mesh.RestPositions.Num());
			for (int32 v = 0; v < Panel2Stretch.Num(); ++v)
			{
				if (Panel2Stretch[v] > SafeMaxStretch)
				{
					PosedStretchHighlight[v] = FColor(255, 105, 30, 225);
				}
			}

			const bool bHasLeakReticle = (Report.TopBonePairOffenders.Num() > 0);
			const FVector3f LeakReticlePos = bHasLeakReticle ? FVector3f(Report.TopBonePairOffenders[0].CentroidCm) : FVector3f::ZeroVector;

			TArray<FColor> PanelRest;
			TArray<FColor> PanelPosed;
			TArray<FColor> PanelLeak;
			RasterizeMeshOrthoClayPanel(Mesh, Sk, Mesh.RestPositions, nullptr, &RestFoldedTris, SharedBounds, StripRes, PanelRest, nullptr);
			RasterizeMeshOrthoClayPanel(Mesh, Sk, Panel2Positions, &PosedStretchHighlight, &Panel2Folded, SharedBounds, StripRes, PanelPosed, nullptr);
			RasterizeMeshOrthoClayPanel(Mesh, Sk, Mesh.RestPositions, &LeakVertHighlight, nullptr, SharedBounds, StripRes, PanelLeak, bHasLeakReticle ? &LeakReticlePos : nullptr);

			if (ComposeSkinWeightDiagnosticStripPng(
				Config.OptionalDiagnosticStripPngPath,
				StripRes,
				PanelRest,
				PanelPosed,
				PanelLeak,
				Report))
			{
				Report.DiagnosticStripPngPath = FPaths::ConvertRelativePathToFull(Config.OptionalDiagnosticStripPngPath);
			}
		}

		// 9. Serialize JSON and format concise summary log.
		Report.SummaryJson = SerializeReportToJson(Report);
		const FString TopLeakStr = (Report.TopBonePairOffenders.Num() > 0)
			? FString::Printf(TEXT("%s<-%s(%dV,maxW=%.2f)"),
				*Report.TopBonePairOffenders[0].HostBoneName,
				*Report.TopBonePairOffenders[0].LeakedBoneName,
				Report.TopBonePairOffenders[0].AffectedVertexCount,
				Report.TopBonePairOffenders[0].MaxLeakedWeight)
			: TEXT("None");

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — SkinWeightOptics] %s (%s | PrimaryStage=%s | Target=%s LOD%d %dV/%dT | Leaks=%dV TopLeak=%s Unnorm=%dV | StageA Fold=%d Crease=%.1fdeg | StageB(%s) Fold=%d Stretch=%.2fx | StageC(%s) Fold=%d Stretch=%.2fx)"),
			Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
			*Report.FailureCode,
			*Report.PrimaryDefectStage,
			*Report.TargetName,
			Report.EvaluatedLod,
			Report.TotalVertexCount,
			Report.TotalTriangleCount,
			Report.CrossRegionLeakVertexCount,
			*TopLeakStr,
			Report.ZeroOrUnnormalizedVertexCount,
			Report.StageA_RestPose.FoldedOrInvertedTriangleCount,
			Report.StageA_RestPose.MaxDihedralCreaseDeg,
			*Report.StageB_PosedLbs.StageLabel,
			Report.StageB_PosedLbs.FoldedOrInvertedTriangleCount,
			Report.StageB_PosedLbs.MaxEdgeStretchRatio,
			Report.StageC_LiveGpuOrSim.bEvaluated ? *Report.StageC_LiveGpuOrSim.StageLabel : TEXT("Skipped"),
			Report.StageC_LiveGpuOrSim.FoldedOrInvertedTriangleCount,
			Report.StageC_LiveGpuOrSim.MaxEdgeStretchRatio);

		return Report;
	}
}

#endif // ADO_WITH_SKIN_WEIGHT_OPTICS

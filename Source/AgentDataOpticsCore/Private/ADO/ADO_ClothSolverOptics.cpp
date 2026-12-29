// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ Chaos Cloth Weight-Map / Tether Graph, Self-Fold Gash, Sub-Cloth Slip & Stride Suction Optics Lens
// (ZERO UHT macros, vendor-safe via ADO_NS / ADO_API, zero link dependency on ChaosCloth plugin).

#include "ADO/ADO_ClothSolverOptics.h"

#if ADO_WITH_CLOTH_SOLVER_OPTICS

#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "Animation/AnimAttributes.h"
#include "Animation/AnimComposite.h"
#include "Animation/AnimCurveTypes.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimationPoseData.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimSequenceBase.h"
#include "Animation/AnimSingleNodeInstance.h"
#include "Animation/AnimStreamable.h"
#include "Animation/AttributesRuntime.h"
#include "Animation/Skeleton.h"
#include "BoneContainer.h"
#include "BonePose.h"
#include "ClothCollisionSource.h"
#include "ClothLODData.h"
#include "ClothPhysicalMeshData.h"
#include "ClothTetherData.h"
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
#include "PhysicsEngine/SkeletalBodySetup.h"
#include "PointWeightMap.h"
#include "ReferenceSkeleton.h"
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "RenderingThread.h"
#include "RHI.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UObject/UnrealType.h"

namespace ADO_NS
{
	namespace ClothSolverInternal
	{
		enum class EAnatRegion : uint8
		{
			Unknown,
			TorsoPelvisSkirt,
			ArmOrHand,
			Thigh,
			LowerLegOrFoot,
			HeadOrNeck
		};

		static FIntVector QuantizeCell(const FVector3f& P, float CellSize)
		{
			const float Inv = 1.0f / FMath::Max(CellSize, 1.0e-3f);
			return FIntVector(
				FMath::FloorToInt32(P.X * Inv),
				FMath::FloorToInt32(P.Y * Inv),
				FMath::FloorToInt32(P.Z * Inv));
		}

		// Classify double-wall inner-shell vertices on a compiled Chaos cloth FClothPhysicalMeshData
		// using connected smooth-shell Gauss divergence flux (multi-tube pants/sleeves safe).
		static void ComputeSimPhysMeshNormalsAndInnerFlags(
			const FClothPhysicalMeshData& PhysMesh,
			const FVector3f& CharUpF,
			TArray<FVector3f>& OutSimNorms,
			TArray<bool>& OutInnerFlag,
			TArray<int32>* OutPairedOuterVert = nullptr)
		{
			const int32 NumSimV = PhysMesh.Vertices.Num();
			OutSimNorms = PhysMesh.Normals;
			if (OutSimNorms.Num() != NumSimV)
			{
				OutSimNorms.Init(FVector3f::ZeroVector, NumSimV);
				for (int32 i = 0; i + 2 < PhysMesh.Indices.Num(); i += 3)
				{
					const uint32 i0 = PhysMesh.Indices[i], i1 = PhysMesh.Indices[i + 1], i2 = PhysMesh.Indices[i + 2];
					if (i0 >= static_cast<uint32>(NumSimV) || i1 >= static_cast<uint32>(NumSimV) || i2 >= static_cast<uint32>(NumSimV)) continue;
					const FVector3f Cross = FVector3f::CrossProduct(PhysMesh.Vertices[i2] - PhysMesh.Vertices[i0], PhysMesh.Vertices[i1] - PhysMesh.Vertices[i0]);
					if (!Cross.ContainsNaN()) { OutSimNorms[i0] += Cross; OutSimNorms[i1] += Cross; OutSimNorms[i2] += Cross; }
				}
				for (FVector3f& N : OutSimNorms) N.Normalize();
			}

			OutInnerFlag.Init(false, NumSimV);
			if (OutPairedOuterVert)
			{
				OutPairedOuterVert->Init(INDEX_NONE, NumSimV);
			}
			if (NumSimV < 3) return;

			TMap<FIntVector, TArray<int32>> SimPairGrid;
			constexpr float PairCell = 0.65f;
			FVector3f SimCentroid = FVector3f::ZeroVector;
			int32 SimValidVerts = 0;
			for (int32 v = 0; v < NumSimV; ++v)
			{
				const FVector3f& P = PhysMesh.Vertices[v];
				if (!P.ContainsNaN() && P.GetAbsMax() < 1.0e5f)
				{
					SimPairGrid.FindOrAdd(QuantizeCell(P, PairCell)).Add(v);
					SimCentroid += P;
					++SimValidVerts;
				}
			}
			if (SimValidVerts > 0) SimCentroid /= static_cast<float>(SimValidVerts);

			TArray<int32> SimShellParent;
			SimShellParent.SetNumUninitialized(NumSimV);
			for (int32 v = 0; v < NumSimV; ++v) SimShellParent[v] = v;
			auto FindSimShell = [&](int32 x) -> int32
			{
				while (SimShellParent[x] != x) { SimShellParent[x] = SimShellParent[SimShellParent[x]]; x = SimShellParent[x]; }
				return x;
			};
			auto UnionSimShell = [&](int32 a, int32 b)
			{
				const int32 ra = FindSimShell(a), rb = FindSimShell(b);
				if (ra != rb) SimShellParent[rb] = ra;
			};
			for (int32 i = 0; i + 2 < PhysMesh.Indices.Num(); i += 3)
			{
				const uint32 i0 = PhysMesh.Indices[i], i1 = PhysMesh.Indices[i + 1], i2 = PhysMesh.Indices[i + 2];
				if (i0 >= static_cast<uint32>(NumSimV) || i1 >= static_cast<uint32>(NumSimV) || i2 >= static_cast<uint32>(NumSimV)) continue;
				const int32 Vs[3] = { static_cast<int32>(i0), static_cast<int32>(i1), static_cast<int32>(i2) };
				for (int32 e = 0; e < 3; ++e)
				{
					const int32 va = Vs[e], vb = Vs[(e + 1) % 3];
					if (!OutSimNorms[va].IsNearlyZero() && !OutSimNorms[vb].IsNearlyZero() && FVector3f::DotProduct(OutSimNorms[va], OutSimNorms[vb]) > 0.25f)
					{
						UnionSimShell(va, vb);
					}
				}
			}
			constexpr float SimSeamWeldTolSq = 0.005f * 0.005f;
			for (int32 v = 0; v < NumSimV; ++v)
			{
				const FVector3f& Pv = PhysMesh.Vertices[v];
				const FVector3f& Nv = OutSimNorms[v];
				if (Pv.ContainsNaN() || Pv.GetAbsMax() >= 1.0e5f || Nv.IsNearlyZero()) continue;
				const FIntVector C = QuantizeCell(Pv, PairCell);
				for (int32 dx = -1; dx <= 1; ++dx)
				{
					for (int32 dy = -1; dy <= 1; ++dy)
					{
						for (int32 dz = -1; dz <= 1; ++dz)
						{
							if (const TArray<int32>* Bucket = SimPairGrid.Find(C + FIntVector(dx, dy, dz)))
							{
								for (const int32 u : *Bucket)
								{
									if (u <= v) continue;
									if (FVector3f::DistSquared(Pv, PhysMesh.Vertices[u]) <= SimSeamWeldTolSq &&
										!OutSimNorms[u].IsNearlyZero() &&
										FVector3f::DotProduct(Nv, OutSimNorms[u]) > 0.25f)
									{
										UnionSimShell(v, u);
									}
								}
							}
						}
					}
				}
			}
			TMap<int32, FVector> SimShellPosSum;
			TMap<int32, int32> SimShellVertCount;
			for (int32 v = 0; v < NumSimV; ++v)
			{
				if (PhysMesh.Vertices[v].ContainsNaN() || PhysMesh.Vertices[v].GetAbsMax() >= 1.0e5f) continue;
				const int32 R = FindSimShell(v);
				SimShellPosSum.FindOrAdd(R) += FVector(PhysMesh.Vertices[v]);
				++SimShellVertCount.FindOrAdd(R);
			}
			TMap<int32, FVector> SimShellCent;
			for (const auto& KV : SimShellPosSum) SimShellCent.Add(KV.Key, KV.Value / static_cast<double>(FMath::Max(SimShellVertCount.FindRef(KV.Key), 1)));
			TMap<int32, double> SimShellFlux;
			TMap<int32, double> SimShellArea;
			for (int32 i = 0; i + 2 < PhysMesh.Indices.Num(); i += 3)
			{
				const uint32 i0 = PhysMesh.Indices[i], i1 = PhysMesh.Indices[i + 1], i2 = PhysMesh.Indices[i + 2];
				if (i0 >= static_cast<uint32>(NumSimV) || i1 >= static_cast<uint32>(NumSimV) || i2 >= static_cast<uint32>(NumSimV)) continue;
				const int32 R0 = FindSimShell(static_cast<int32>(i0));
				if (R0 != FindSimShell(static_cast<int32>(i1)) || R0 != FindSimShell(static_cast<int32>(i2))) continue;
				const FVector P0(PhysMesh.Vertices[i0]), P1(PhysMesh.Vertices[i1]), P2(PhysMesh.Vertices[i2]);
				if (P0.ContainsNaN() || P1.ContainsNaN() || P2.ContainsNaN()) continue;
				const FVector AreaN = FVector::CrossProduct(P2 - P0, P1 - P0);
				if (const FVector* Cent = SimShellCent.Find(R0))
				{
					SimShellFlux.FindOrAdd(R0) += FVector::DotProduct((P0 + P1 + P2) / 3.0 - *Cent, AreaN);
					SimShellArea.FindOrAdd(R0) += AreaN.Size();
				}
			}

			for (int32 v = 0; v < NumSimV; ++v)
			{
				const FVector3f& Pv = PhysMesh.Vertices[v];
				const FVector3f& Nv = OutSimNorms[v];
				if (Pv.ContainsNaN() || Pv.GetAbsMax() >= 1.0e5f || Nv.IsNearlyZero()) continue;
				const int32 ShellV = FindSimShell(v);
				const double FluxV = SimShellFlux.FindRef(ShellV);
				const double AreaV = SimShellArea.FindRef(ShellV);
				const FIntVector C = QuantizeCell(Pv, PairCell);
				int32 BestOuter = INDEX_NONE;
				float BestD2 = 0.60f * 0.60f;
				for (int32 dx = -1; dx <= 1; ++dx)
				{
					for (int32 dy = -1; dy <= 1; ++dy)
					{
						for (int32 dz = -1; dz <= 1; ++dz)
						{
							if (const TArray<int32>* Bucket = SimPairGrid.Find(C + FIntVector(dx, dy, dz)))
							{
								for (const int32 u : *Bucket)
								{
									if (u == v) continue;
									const FVector3f& Pu = PhysMesh.Vertices[u];
									const FVector3f& Nu = OutSimNorms[u];
									if (Pu.ContainsNaN() || Nu.IsNearlyZero() || FVector3f::DotProduct(Nv, Nu) > -0.60f) continue;
									const FVector3f Diff = Pu - Pv;
									const float D2 = Diff.SizeSquared();
									if (D2 < 0.012f * 0.012f || D2 >= BestD2) continue;
									const float Along = FVector3f::DotProduct(Diff, -Nv);
									if (Along < 0.012f || Along > 0.60f) continue;
									const int32 ShellU = FindSimShell(u);
									const double FluxU = SimShellFlux.FindRef(ShellU);
									const double AreaU = SimShellArea.FindRef(ShellU);
									if (ShellV != ShellU && FMath::Abs(FluxU - FluxV) > 0.25 * (AreaU + AreaV))
									{
										if (FluxV >= FluxU) continue;
									}
									else
									{
										const FVector3f MidPt = 0.5f * (Pv + Pu);
										const FVector3f Out3D = MidPt - SimCentroid;
										const FVector3f OutHoriz = Out3D - CharUpF * FVector3f::DotProduct(Out3D, CharUpF);
										const FVector3f OutwardDir = (OutHoriz.SizeSquared() >= 1.0f) ? OutHoriz.GetSafeNormal() : Out3D.GetSafeNormal();
										if (OutwardDir.IsNearlyZero()) continue;
										if (FVector3f::DotProduct(Nv, OutwardDir) >= FVector3f::DotProduct(Nu, OutwardDir)) continue;
									}
									BestD2 = D2;
									BestOuter = u;
								}
							}
						}
					}
				}
				if (BestOuter != INDEX_NONE)
				{
					OutInnerFlag[v] = true;
					if (OutPairedOuterVert)
					{
						(*OutPairedOuterVert)[v] = BestOuter;
					}
				}
			}
		}

		static uint64 MakeEdgeKey(int32 A, int32 B)
		{
			const uint32 Lo = static_cast<uint32>(FMath::Min(A, B));
			const uint32 Hi = static_cast<uint32>(FMath::Max(A, B));
			return (static_cast<uint64>(Hi) << 32) | static_cast<uint64>(Lo);
		}

		static TArray<FString> TokenizeBoneName(const FName Name)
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
				if (!Cur.IsEmpty() &&
					((FChar::IsUpper(Ch) && FChar::IsLower(Raw[i - 1])) ||
					 (FChar::IsDigit(Ch) != FChar::IsDigit(Raw[i - 1]))))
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
			for (const FString& T : Toks)
			{
				for (const TCHAR* Target : Targets)
				{
					if (T == Target) return true;
				}
			}
			return false;
		}

		static bool IsHelperBone(const FName Name)
		{
			const TArray<FString> Toks = TokenizeBoneName(Name);
			return HasAnyToken(Toks, { TEXT("twist"), TEXT("corrective"), TEXT("ik"), TEXT("vb"), TEXT("helper"), TEXT("fwd"), TEXT("bwd"), TEXT("in"), TEXT("out") });
		}

		static EAnatRegion ClassifyBoneRegion(const FName BoneName)
		{
			const TArray<FString> Toks = TokenizeBoneName(BoneName);
			if (HasAnyToken(Toks, { TEXT("upperarm"), TEXT("lowerarm"), TEXT("forearm"), TEXT("arm"), TEXT("hand"), TEXT("wrist"), TEXT("elbow"), TEXT("thumb"), TEXT("index"), TEXT("middle"), TEXT("ring"), TEXT("pinky"), TEXT("finger") }))
			{
				return EAnatRegion::ArmOrHand;
			}
			if (HasAnyToken(Toks, { TEXT("calf"), TEXT("shin"), TEXT("lowerleg"), TEXT("foot"), TEXT("ankle"), TEXT("ball"), TEXT("toe") }))
			{
				return EAnatRegion::LowerLegOrFoot;
			}
			if (HasAnyToken(Toks, { TEXT("thigh"), TEXT("upperleg") }))
			{
				return EAnatRegion::Thigh;
			}
			if (HasAnyToken(Toks, { TEXT("head"), TEXT("neck"), TEXT("jaw") }))
			{
				return EAnatRegion::HeadOrNeck;
			}
			if (HasAnyToken(Toks, { TEXT("pelvis"), TEXT("hips"), TEXT("hip"), TEXT("spine"), TEXT("chest"), TEXT("torso"), TEXT("rib"), TEXT("clavicle"), TEXT("breast"), TEXT("pec"), TEXT("pectoral"), TEXT("pectoralis"), TEXT("glute"), TEXT("butt"), TEXT("skirt"), TEXT("waist"), TEXT("belly"), TEXT("abdomen") }))
			{
				return EAnatRegion::TorsoPelvisSkirt;
			}
			return EAnatRegion::Unknown;
		}

		static bool IsDynamicTissueBone(const FName BoneName)
		{
			const TArray<FString> Toks = TokenizeBoneName(BoneName);
			return HasAnyToken(Toks, { TEXT("breast"), TEXT("pec"), TEXT("pectoral"), TEXT("pectoralis"), TEXT("glute"), TEXT("butt"), TEXT("pelvis"), TEXT("hips"), TEXT("hip"), TEXT("thigh"), TEXT("upperleg"), TEXT("skirt"), TEXT("belly"), TEXT("abdomen"), TEXT("spine") });
		}

		static bool IsSoftBodyFleshAuxiliaryBone(const FName BoneName)
		{
			const FString Raw = BoneName.ToString();
			if (Raw.StartsWith(TEXT("pp_"), ESearchCase::IgnoreCase) ||
				Raw.StartsWith(TEXT("sbp_"), ESearchCase::IgnoreCase))
			{
				return true;
			}
			const TArray<FString> Toks = TokenizeBoneName(BoneName);
			return HasAnyToken(Toks, { TEXT("breast"), TEXT("boob"), TEXT("mammary"), TEXT("glute"), TEXT("butt"), TEXT("flesh"), TEXT("jiggle"), TEXT("softbody"), TEXT("belly") });
		}

		static bool IsPectoralOrCorrectiveRbfBone(const FName BoneName)
		{
			const TArray<FString> Toks = TokenizeBoneName(BoneName);
			if (HasAnyToken(Toks, { TEXT("pec"), TEXT("pectoral"), TEXT("pectoralis"), TEXT("rbf"), TEXT("corrective"), TEXT("corr") }))
			{
				return true;
			}
			return HasAnyToken(Toks, { TEXT("clavicle") }) && HasAnyToken(Toks, { TEXT("out"), TEXT("in"), TEXT("fwd"), TEXT("bwd"), TEXT("up"), TEXT("dn") });
		}

		// UE 5.9 Chaos::Softs::FPBDStiffness::CalcExponentialParameterFit (PBDStiffness.h:26, 116-146):
		// DefaultParameterFitBase = 1000.0 -> (1000^x - 1) / 999 for x in (0, 1).
		static float CalcChaosExponentialStiffness(float InValue)
		{
			if (!FMath::IsFinite(InValue) || InValue <= 1.0e-6f) return 0.0f;
			if (InValue >= 1.0f - 1.0e-6f) return 1.0f;
			return static_cast<float>((FMath::Pow(1000.0, static_cast<double>(InValue)) - 1.0) / 999.0);
		}

		// Zero-link lookup for UE 5.9 EChaosWeightMapTarget (ChaosWeightMapTarget.h:13-37) with FirstUserTarget fallback.
		static uint8 ResolveChaosWeightMapTargetId(const TCHAR* TargetEntryName, uint8 FallbackOffsetFromFirstUser)
		{
			if (const UEnum* ChaosEnum = FindFirstObject<UEnum>(TEXT("EChaosWeightMapTarget"), EFindFirstObjectOptions::EnsureIfAmbiguous))
			{
				const int64 Val = ChaosEnum->GetValueByNameString(TargetEntryName);
				if (Val != INDEX_NONE && Val >= 0 && Val <= 255)
				{
					return static_cast<uint8>(Val);
				}
			}
			return static_cast<uint8>(static_cast<uint8>(EWeightMapTargetCommon::FirstUserTarget) + FallbackOffsetFromFirstUser);
		}

		static void DeriveSkeletonAxesAndThighs(
			const FReferenceSkeleton& RefSkel,
			const TArray<FTransform>& BoneCS,
			FVector& OutUp,
			FVector& OutLeft,
			FVector& OutFwd,
			int32& OutThighL,
			int32& OutThighR,
			int32& OutCalfL,
			int32& OutCalfR,
			int32& OutPelvis)
		{
			OutUp = FVector::ZAxisVector;
			OutLeft = FVector::XAxisVector;
			OutFwd = FVector::YAxisVector;
			OutThighL = OutThighR = OutCalfL = OutCalfR = OutPelvis = INDEX_NONE;

			const int32 RawNum = FMath::Min(RefSkel.GetRawBoneNum(), BoneCS.Num());
			int32 NeckIdx = INDEX_NONE, ArmL = INDEX_NONE, ArmR = INDEX_NONE, FootL = INDEX_NONE, BallL = INDEX_NONE;

			for (int32 b = 0; b < RawNum; ++b)
			{
				const FName BName = RefSkel.GetBoneName(b);
				if (IsHelperBone(BName)) continue;
				const TArray<FString> Toks = TokenizeBoneName(BName);
				const bool bL = HasAnyToken(Toks, { TEXT("l"), TEXT("left") });
				const bool bR = HasAnyToken(Toks, { TEXT("r"), TEXT("right") });

				if (OutPelvis == INDEX_NONE && HasAnyToken(Toks, { TEXT("pelvis"), TEXT("hips"), TEXT("hip") })) OutPelvis = b;
				if (NeckIdx == INDEX_NONE && HasAnyToken(Toks, { TEXT("neck"), TEXT("head") })) NeckIdx = b;
				if (HasAnyToken(Toks, { TEXT("thigh"), TEXT("upperleg") }))
				{
					if (bL && OutThighL == INDEX_NONE) OutThighL = b;
					else if (bR && OutThighR == INDEX_NONE) OutThighR = b;
				}
				if (HasAnyToken(Toks, { TEXT("calf"), TEXT("shin"), TEXT("lowerleg") }))
				{
					if (bL && OutCalfL == INDEX_NONE) OutCalfL = b;
					else if (bR && OutCalfR == INDEX_NONE) OutCalfR = b;
				}
				if (HasAnyToken(Toks, { TEXT("upperarm"), TEXT("clavicle") }))
				{
					if (bL && ArmL == INDEX_NONE) ArmL = b;
					else if (bR && ArmR == INDEX_NONE) ArmR = b;
				}
				if (bL && FootL == INDEX_NONE && HasAnyToken(Toks, { TEXT("foot"), TEXT("ankle") })) FootL = b;
				if (bL && BallL == INDEX_NONE && HasAnyToken(Toks, { TEXT("ball"), TEXT("toe") })) BallL = b;
			}

			if (OutPelvis != INDEX_NONE && NeckIdx != INDEX_NONE)
			{
				const FVector UpV = BoneCS[NeckIdx].GetLocation() - BoneCS[OutPelvis].GetLocation();
				if (UpV.SizeSquared() > 25.0) OutUp = UpV.GetSafeNormal();
			}
			FVector LeftV = FVector::ZeroVector;
			if (OutThighL != INDEX_NONE && OutThighR != INDEX_NONE)
			{
				LeftV = BoneCS[OutThighL].GetLocation() - BoneCS[OutThighR].GetLocation();
			}
			else if (ArmL != INDEX_NONE && ArmR != INDEX_NONE)
			{
				LeftV = BoneCS[ArmL].GetLocation() - BoneCS[ArmR].GetLocation();
			}
			if (!LeftV.IsNearlyZero())
			{
				LeftV = LeftV - OutUp * FVector::DotProduct(LeftV, OutUp);
				if (LeftV.Normalize()) OutLeft = LeftV;
			}
			// Guard against collinear OutLeft/OutUp (e.g., side-lying rig without thigh/arm bones)
			if (FMath::Abs(FVector::DotProduct(OutLeft, OutUp)) > 0.9)
			{
				FVector Alt = (FMath::Abs(OutUp.X) < 0.9) ? FVector::XAxisVector : FVector::YAxisVector;
				Alt = Alt - OutUp * FVector::DotProduct(Alt, OutUp);
				if (Alt.Normalize()) OutLeft = Alt;
			}
			OutFwd = FVector::CrossProduct(OutUp, OutLeft).GetSafeNormal();
			if (FootL != INDEX_NONE && BallL != INDEX_NONE)
			{
				if (FVector::DotProduct(BoneCS[BallL].GetLocation() - BoneCS[FootL].GetLocation(), OutFwd) < 0.0)
				{
					OutFwd = -OutFwd;
				}
			}
			else if (OutUp.Z > 0.7 && OutLeft.X > 0.7 && OutFwd.Y < 0.0)
			{
				OutFwd = -OutFwd;
			}
		}

		// Zero-link reflection helper to read float or FChaosClothWeightedValue::{Low,High} from UClothConfigBase subclasses
		static bool TryReadFloatProperty(const UObject* Obj, const TCHAR* PropName, float& OutVal)
		{
			if (!Obj) return false;
			if (const FFloatProperty* FP = FindFProperty<FFloatProperty>(Obj->GetClass(), PropName))
			{
				const float V = FP->GetPropertyValue_InContainer(Obj);
				if (FMath::IsFinite(V)) { OutVal = V; return true; }
			}
			if (const FDoubleProperty* DP = FindFProperty<FDoubleProperty>(Obj->GetClass(), PropName))
			{
				const double V = DP->GetPropertyValue_InContainer(Obj);
				if (FMath::IsFinite(V)) { OutVal = static_cast<float>(V); return true; }
			}
			return false;
		}

		static bool TryReadWeightedValueLowHigh(const UObject* Obj, const TCHAR* StructPropName, float& OutLow, float& OutHigh)
		{
			if (!Obj) return false;
			const FStructProperty* SP = FindFProperty<FStructProperty>(Obj->GetClass(), StructPropName);
			if (!SP || !SP->Struct) return false;
			const void* StructPtr = SP->ContainerPtrToValuePtr<void>(Obj);
			if (!StructPtr) return false;
			const FFloatProperty* LowP = FindFProperty<FFloatProperty>(SP->Struct, TEXT("Low"));
			const FFloatProperty* HighP = FindFProperty<FFloatProperty>(SP->Struct, TEXT("High"));
			if (!LowP || !HighP) return false;
			const float L = LowP->GetPropertyValue_InContainer(StructPtr);
			const float H = HighP->GetPropertyValue_InContainer(StructPtr);
			if (!FMath::IsFinite(L) || !FMath::IsFinite(H)) return false;
			OutLow = L;
			OutHigh = H;
			return true;
		}

		static bool TryEvaluateAnimPoseCS(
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
			if (!AnimAsset->IsA<UAnimSequence>() &&
				!AnimAsset->IsA<UAnimComposite>() &&
				!AnimAsset->IsA<UAnimStreamable>())
			{
				return false;
			}
			if (AnimAsset->IsValidAdditive()) return false;

			USkeleton* MeshSkel = SkelMesh->GetSkeleton();
			USkeleton* AnimSkel = AnimAsset->GetSkeleton();
			if (!MeshSkel || !AnimSkel) return false;
#if WITH_EDITORONLY_DATA
			if (!MeshSkel->IsCompatibleForRuntime(AnimSkel)) return false;
#else
			if (MeshSkel != AnimSkel && !AnimSkel->IsCompatibleMesh(SkelMesh)) return false;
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
			FAnimExtractContext ExtractCtx(static_cast<double>(ClampedT), false);
			AnimAsset->GetAnimationPose(PoseData, ExtractCtx);

			const TArray<FTransform>& RefLocal = RefSkel.GetRefBonePose();
			TArray<FTransform> LocalPose = RefLocal;
			if (LocalPose.Num() < NumBones) LocalPose.SetNum(NumBones);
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
				if (OutBoneCS[b].ContainsNaN() && RefCS.IsValidIndex(b)) OutBoneCS[b] = RefCS[b];
				OutBoneCS[b].NormalizeRotation();
			}
			return true;
		}

		// Extracts live component-space bone transforms honoring LeaderPoseComponent + GetValidMeshPoseTransforms() + VirtualBones
		static bool TryGetLivePoseCS(
			const USkinnedMeshComponent* SkelComp,
			const USkeletalMesh* SkelMesh,
			const TArray<FTransform>& RefCS,
			TArray<FTransform>& OutLiveCS,
			bool bRequireNonRef = true)
		{
			if (!SkelComp || !SkelMesh) return false;
			const USkinnedMeshComponent* PoseProvider = SkelComp->LeaderPoseComponent.IsValid()
				? SkelComp->LeaderPoseComponent.Get()
				: static_cast<const USkinnedMeshComponent*>(SkelComp);
			if (!PoseProvider || !PoseProvider->IsRegistered() || PoseProvider->GetNumComponentSpaceTransforms() <= 0)
			{
				return false;
			}
			const FReferenceSkeleton& RefSkel = SkelMesh->GetRefSkeleton();
			const int32 NumBones = RefCS.Num();
			const int32 RawCount = FMath::Min(RefSkel.GetRawBoneNum(), NumBones);
			const TArray<FTransform>& RefLocal = RefSkel.GetRefBonePose();
			const bool bIsFollower = (PoseProvider != SkelComp);
			const TArray<int32>& LeaderMap = SkelComp->GetLeaderBoneMap();
			const int32 ProviderCount = PoseProvider->GetNumComponentSpaceTransforms();
			const TBitArray<>& ValidMask = PoseProvider->GetValidMeshPoseTransforms();
			const bool bMaskAllFalse = (!ValidMask.IsEmpty() && ValidMask.Find(true) == INDEX_NONE);
			if (bMaskAllFalse) return false;
			const bool bHasValidMask = (ValidMask.Num() == ProviderCount);

			OutLiveCS = RefCS;
			TBitArray<> Resolved(false, NumBones);
			bool bDiffers = false;
			int32 DirectResolvedCount = 0;

			auto Record = [&](int32 b, FTransform TM, bool bDirect = false)
			{
				TM.NormalizeRotation();
				OutLiveCS[b] = TM;
				Resolved[b] = true;
				if (bDirect) ++DirectResolvedCount;
				if (FVector::DistSquared(TM.GetLocation(), RefCS[b].GetLocation()) > 0.25 ||
					TM.GetRotation().AngularDistance(RefCS[b].GetRotation()) > FMath::DegreesToRadians(3.0))
				{
					bDiffers = true;
				}
			};

			for (int32 b = 0; b < NumBones; ++b)
			{
				if (bIsFollower)
				{
					if (LeaderMap.IsValidIndex(b))
					{
						const int32 LI = LeaderMap[b];
						if (LI >= 0 && LI < ProviderCount && (!bHasValidMask || ValidMask[LI]))
						{
							const FTransform& TM = PoseProvider->GetComponentSpaceTransforms()[LI];
							if (!TM.ContainsNaN()) Record(b, TM, true);
						}
					}
				}
				else if (b < ProviderCount && (!bHasValidMask || ValidMask[b]))
				{
					const FTransform& TM = PoseProvider->GetComponentSpaceTransforms()[b];
					if (!TM.ContainsNaN()) Record(b, TM, true);
				}
			}
			for (int32 b = 0; b < RawCount; ++b)
			{
				if (Resolved[b]) continue;
				const int32 P = RefSkel.GetParentIndex(b);
				if (P != INDEX_NONE && P < b && RefLocal.IsValidIndex(b))
				{
					const FTransform TM = RefLocal[b] * OutLiveCS[P];
					if (!TM.ContainsNaN()) Record(b, TM);
				}
				else
				{
					Resolved[b] = true;
				}
			}
			if (RawCount < NumBones)
			{
				const USkeleton* Skel = SkelMesh->GetSkeleton();
				const int32 MaxPasses = FMath::Max(1, NumBones - RawCount);
				for (int32 Pass = 0; Pass < MaxPasses; ++Pass)
				{
					bool bProgress = false;
					for (int32 b = RawCount; b < NumBones; ++b)
					{
						if (Resolved[b] || !Skel) continue;
						const FName VBName = RefSkel.GetBoneName(b);
						for (const FVirtualBone& VB : Skel->GetVirtualBones())
						{
							if (VB.VirtualBoneName == VBName)
							{
								const int32 TIdx = RefSkel.FindBoneIndex(VB.TargetBoneName);
								if (TIdx >= 0 && TIdx < NumBones && Resolved[TIdx] && !OutLiveCS[TIdx].ContainsNaN())
								{
									Record(b, OutLiveCS[TIdx]);
									bProgress = true;
								}
								break;
							}
						}
					}
					if (!bProgress) break;
				}
			}
			return bRequireNonRef ? bDiffers : (DirectResolvedCount > 0);
		}

		static bool DoPosesDiffer(const TArray<FTransform>& A, const TArray<FTransform>& B)
		{
			const int32 N = FMath::Min(A.Num(), B.Num());
			const double RotTolRad = FMath::DegreesToRadians(0.25);
			for (int32 i = 0; i < N; ++i)
			{
				if (A[i].ContainsNaN() || B[i].ContainsNaN()) continue;
				if (FVector::DistSquared(A[i].GetLocation(), B[i].GetLocation()) > 0.0025 ||
					A[i].GetRotation().AngularDistance(B[i].GetRotation()) > RotTolRad)
				{
					return true;
				}
			}
			return false;
		}

		struct FSimPointDot
		{
			FVector Pos;
			FColor Color;
			int32 Radius = 1;
		};

		struct FSimLineSeg
		{
			FVector A;
			FVector B;
			FColor Color;
		};

		static void DrawLine2D(TArray<FColor>& Img, int32 W, int32 H, int32 x0, int32 y0, int32 x1, int32 y1, FColor Col)
		{
			const int32 dx = FMath::Abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
			const int32 dy = -FMath::Abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
			int32 err = dx + dy;
			for (int32 step = 0; step < 4096; ++step)
			{
				if (x0 >= 0 && x0 < W && y0 >= 0 && y0 < H) Img[y0 * W + x0] = Col;
				if (x0 == x1 && y0 == y1) break;
				const int32 e2 = 2 * err;
				if (e2 >= dy) { err += dy; x0 += sx; }
				if (e2 <= dx) { err += dx; y0 += sy; }
			}
		}

		static void RenderOrthoClothPanel(
			const TArray<FVector3f>& Positions,
			const TArray<uint32>& Indices,
			const TArray<FSimPointDot>& Dots,
			const TArray<FSimLineSeg>& Lines,
			const FBox& Bounds,
			const FVector& CamFwd,
			const FVector& CamRight,
			const FVector& CamUp,
			int32 Res,
			const FString& HeaderText,
			const FString& SubText,
			TArray<FColor>& OutPanel)
		{
			OutPanel.Init(FColor(18, 20, 26, 255), Res * Res);
			TArray<float> ZBuf;
			ZBuf.Init(-FLT_MAX, Res * Res);

			const FVector Center = Bounds.IsValid ? Bounds.GetCenter() : FVector::ZeroVector;
			const FVector Ext = Bounds.IsValid ? Bounds.GetExtent() : FVector(50.0);
			const double HalfW = FMath::Max(FMath::Abs(CamRight.X) * Ext.X + FMath::Abs(CamRight.Y) * Ext.Y + FMath::Abs(CamRight.Z) * Ext.Z, 10.0) * 1.18;
			const double HalfH = FMath::Max(FMath::Abs(CamUp.X) * Ext.X + FMath::Abs(CamUp.Y) * Ext.Y + FMath::Abs(CamUp.Z) * Ext.Z, 10.0) * 1.24;
			const double HalfSpan = FMath::Max(HalfW, HalfH);
			const double InvSpan = 1.0 / (2.0 * HalfSpan);
			const int32 PadTop = 30;
			const int32 DrawH = FMath::Max(Res - PadTop - 8, 16);

			auto ProjectPt = [&](const FVector& P, float& OutX, float& OutY, float& OutZ) -> bool
			{
				if (P.ContainsNaN()) return false;
				const FVector Rel = P - Center;
				OutX = static_cast<float>((FVector::DotProduct(Rel, CamRight) * InvSpan + 0.5) * static_cast<double>(Res - 1));
				OutY = static_cast<float>(static_cast<double>(PadTop) + (0.5 - FVector::DotProduct(Rel, CamUp) * InvSpan) * static_cast<double>(DrawH - 1));
				OutZ = static_cast<float>(-FVector::DotProduct(Rel, CamFwd));
				return FMath::IsFinite(OutX) && FMath::IsFinite(OutY) && FMath::IsFinite(OutZ);
			};

			const int32 NumV = Positions.Num();
			for (int32 i = 0; i + 2 < Indices.Num(); i += 3)
			{
				const uint32 i0 = Indices[i], i1 = Indices[i + 1], i2 = Indices[i + 2];
				if (i0 >= static_cast<uint32>(NumV) || i1 >= static_cast<uint32>(NumV) || i2 >= static_cast<uint32>(NumV)) continue;
				const FVector P0(Positions[i0]), P1(Positions[i1]), P2(Positions[i2]);
				float x0, y0, z0, x1, y1, z1, x2, y2, z2;
				if (!ProjectPt(P0, x0, y0, z0) || !ProjectPt(P1, x1, y1, z1) || !ProjectPt(P2, x2, y2, z2)) continue;
				const float Area = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0);
				if (FMath::Abs(Area) < 1.0e-3f) continue;

				FVector FN = FVector::CrossProduct(P2 - P0, P1 - P0).GetSafeNormal();
				const float Shade = FMath::Clamp(0.24f + 0.56f * FMath::Abs(static_cast<float>(FVector::DotProduct(FN, -CamFwd))), 0.16f, 0.85f);
				const uint8 C = static_cast<uint8>(FMath::Clamp(FMath::RoundToInt(Shade * 165.0f), 26, 200));
				const FColor TriCol(C, static_cast<uint8>(FMath::Min(255, C + 4)), static_cast<uint8>(FMath::Min(255, C + 12)), 255);

				const int32 MinX = FMath::Clamp(FMath::FloorToInt(FMath::Min3(x0, x1, x2)), 0, Res - 1);
				const int32 MaxX = FMath::Clamp(FMath::CeilToInt(FMath::Max3(x0, x1, x2)), 0, Res - 1);
				const int32 MinY = FMath::Clamp(FMath::FloorToInt(FMath::Min3(y0, y1, y2)), PadTop, Res - 1);
				const int32 MaxY = FMath::Clamp(FMath::CeilToInt(FMath::Max3(y0, y1, y2)), PadTop, Res - 1);
				const float InvArea = 1.0f / Area;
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
							const float z = w0 * z0 + w1 * z1 + w2 * z2;
							const int32 pIdx = py * Res + px;
							if (z > ZBuf[pIdx]) { ZBuf[pIdx] = z; OutPanel[pIdx] = TriCol; }
						}
					}
				}
			}

			const float DepthBias = static_cast<float>(0.035 * HalfSpan);
			for (const FSimLineSeg& L : Lines)
			{
				float x0, y0, z0, x1, y1, z1;
				if (!ProjectPt(L.A, x0, y0, z0) || !ProjectPt(L.B, x1, y1, z1)) continue;
				DrawLine2D(OutPanel, Res, Res, FMath::RoundToInt(x0), FMath::RoundToInt(y0), FMath::RoundToInt(x1), FMath::RoundToInt(y1), L.Color);
			}

			for (const FSimPointDot& D : Dots)
			{
				float fx, fy, fz;
				if (!ProjectPt(D.Pos, fx, fy, fz)) continue;
				const int32 cx = FMath::RoundToInt(fx), cy = FMath::RoundToInt(fy);
				for (int32 dy = -D.Radius; dy <= D.Radius; ++dy)
				{
					for (int32 dx = -D.Radius; dx <= D.Radius; ++dx)
					{
						if (dx * dx + dy * dy > D.Radius * D.Radius) continue;
						const int32 px = cx + dx, py = cy + dy;
						if (px >= 0 && px < Res && py >= PadTop && py < Res)
						{
							const int32 PixIdx = py * Res + px;
							const bool bInFront = (fz >= ZBuf[PixIdx] - DepthBias);
							const float Alpha = bInFront ? (static_cast<float>(D.Color.A) / 255.0f) : 0.16f;
							const FColor& Dst = OutPanel[PixIdx];
							OutPanel[PixIdx] = FColor(
								static_cast<uint8>(FMath::Clamp(FMath::RoundToInt(Dst.R * (1.0f - Alpha) + D.Color.R * Alpha), 0, 255)),
								static_cast<uint8>(FMath::Clamp(FMath::RoundToInt(Dst.G * (1.0f - Alpha) + D.Color.G * Alpha), 0, 255)),
								static_cast<uint8>(FMath::Clamp(FMath::RoundToInt(Dst.B * (1.0f - Alpha) + D.Color.B * Alpha), 0, 255)),
								255);
						}
					}
				}
			}

			for (int32 y = 0; y < PadTop; ++y)
			{
				for (int32 x = 0; x < Res; ++x) OutPanel[y * Res + x] = FColor(14, 16, 22, 255);
			}
			DrawBitmapText(OutPanel, Res, Res, HeaderText, 6, 4, FColor(240, 244, 252, 255), 1);
			if (!SubText.IsEmpty())
			{
				DrawBitmapText(OutPanel, Res, Res, SubText, 6, 16, FColor(175, 195, 220, 255), 1);
			}
		}

		static void RenderCrossSectionPanel(
			const TArray<FVector2D>& ClothSlicePts,
			const TArray<FVector2D>& SuctionPts,
			const FVector2D& ThighLCenter,
			const FVector2D& ThighRCenter,
			bool bHasThighs,
			int32 Res,
			const FString& HeaderText,
			const FString& SubText,
			TArray<FColor>& OutPanel)
		{
			OutPanel.Init(FColor(18, 20, 26, 255), Res * Res);
			const int32 PadTop = 30;
			const int32 DrawH = FMath::Max(Res - PadTop - 12, 16);

			FBox2D B(ForceInit);
			for (const FVector2D& P : ClothSlicePts) B += P;
			if (bHasThighs) { B += ThighLCenter; B += ThighRCenter; }
			const FVector2D Center = B.bIsValid ? B.GetCenter() : FVector2D::ZeroVector;
			const FVector2D Ext = B.bIsValid ? B.GetExtent() : FVector2D(20.0, 20.0);
			const double HalfSpan = FMath::Max(FMath::Max(Ext.X, Ext.Y), 10.0) * 1.35;
			const double InvSpan = 1.0 / (2.0 * HalfSpan);

			auto MapPt = [&](const FVector2D& P, int32& OutX, int32& OutY)
			{
				OutX = FMath::RoundToInt(((P.X - Center.X) * InvSpan + 0.5) * static_cast<double>(Res - 1));
				OutY = PadTop + FMath::RoundToInt((0.5 - (P.Y - Center.Y) * InvSpan) * static_cast<double>(DrawH - 1));
			};

			auto DrawCircle = [&](const FVector2D& C, int32 RadPx, FColor Col)
			{
				int32 cx, cy;
				MapPt(C, cx, cy);
				for (int32 dy = -RadPx; dy <= RadPx; ++dy)
				{
					for (int32 dx = -RadPx; dx <= RadPx; ++dx)
					{
						if (dx * dx + dy * dy > RadPx * RadPx) continue;
						const int32 px = cx + dx, py = cy + dy;
						if (px >= 0 && px < Res && py >= PadTop && py < Res) OutPanel[py * Res + px] = Col;
					}
				}
			};

			if (bHasThighs)
			{
				int32 lx, ly, rx, ry;
				MapPt(ThighLCenter, lx, ly);
				MapPt(ThighRCenter, rx, ry);
				DrawLine2D(OutPanel, Res, Res, lx, ly, rx, ry, FColor(75, 200, 255, 255));
				DrawCircle(ThighLCenter, 5, FColor(155, 165, 180, 255));
				DrawCircle(ThighRCenter, 5, FColor(155, 165, 180, 255));
			}
			for (const FVector2D& P : ClothSlicePts) DrawCircle(P, 2, FColor(70, 225, 130, 255));
			for (const FVector2D& P : SuctionPts) DrawCircle(P, 3, FColor(255, 45, 185, 255));

			for (int32 y = 0; y < PadTop; ++y)
			{
				for (int32 x = 0; x < Res; ++x) OutPanel[y * Res + x] = FColor(14, 16, 22, 255);
			}
			DrawBitmapText(OutPanel, Res, Res, HeaderText, 6, 4, FColor(240, 244, 252, 255), 1);
			if (!SubText.IsEmpty())
			{
				DrawBitmapText(OutPanel, Res, Res, SubText, 6, 16, FColor(175, 195, 220, 255), 1);
			}
		}
	} // namespace ClothSolverInternal

	FClothSolverOpticsReport AuditClothSolverAndSubClothSlip(
		UObject* TargetClothMeshOrComponent,
		UObject* OptionalUnderlyingBodyComponent,
		UAnimSequenceBase* OptionalAnimationAsset,
		const FClothSolverOpticsConfig& Config)
	{
		using namespace ClothSolverInternal;

		FClothSolverOpticsReport Report;
		auto FailClosed = [&Report](const TCHAR* Code, const FString& Msg) -> FClothSolverOpticsReport
		{
			Report.bPassed = false;
			Report.FailureCode = Code;
			Report.FailureCodes.AddUnique(Code);
			Report.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — ClothSolverOptics] FAIL (%s): %s"), Code, *Msg);
			return Report;
		};

		if (!IsValid(TargetClothMeshOrComponent) ||
			TargetClothMeshOrComponent->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject))
		{
			return FailClosed(TEXT("CLOTH_SOLVER_INVALID_TARGET"), TEXT("TargetClothMeshOrComponent is null, pending kill, or a CDO/archetype."));
		}

		USkinnedMeshComponent* ClothSkinned = Cast<USkinnedMeshComponent>(TargetClothMeshOrComponent);
		USkeletalMeshComponent* ClothComp = Cast<USkeletalMeshComponent>(TargetClothMeshOrComponent);
		USkinnedAsset* ClothSkinnedAsset = ClothSkinned ? ClothSkinned->GetSkinnedAsset() : Cast<USkinnedAsset>(TargetClothMeshOrComponent);
		USkeletalMesh* ClothMesh = Cast<USkeletalMesh>(ClothSkinnedAsset);
		const bool bIsDataflowChaosCloth = (ClothSkinned != nullptr && ClothComp == nullptr && IsChaosClothComponent(ClothSkinned)) ||
			(ClothSkinnedAsset != nullptr && ClothMesh == nullptr);
		if (!IsValid(ClothSkinnedAsset))
		{
			return FailClosed(TEXT("CLOTH_SOLVER_INVALID_TARGET"), TEXT("Target must be a USkeletalMesh, USkeletalMeshComponent, or UE 5.9 UChaosClothComponent/USkinnedAsset with an assigned asset."));
		}
		Report.TargetName = TargetClothMeshOrComponent->GetName();

		// Resolve RefSkeleton CS transforms
		const FReferenceSkeleton& RefSkel = ClothSkinnedAsset->GetRefSkeleton();
		const int32 NumBones = RefSkel.GetNum();
		const TArray<FTransform>& RefLocal = RefSkel.GetRefBonePose();
		TArray<FTransform> RefCS;
		RefCS.SetNum(NumBones);
		for (int32 b = 0; b < NumBones; ++b)
		{
			const int32 P = RefSkel.GetParentIndex(b);
			RefCS[b] = (P != INDEX_NONE && P < b && RefLocal.IsValidIndex(b)) ? (RefLocal[b] * RefCS[P]) : (RefLocal.IsValidIndex(b) ? RefLocal[b] : FTransform::Identity);
			RefCS[b].NormalizeRotation();
		}

		FVector CharUp, CharLeft, CharFwd;
		int32 ThighLIdx, ThighRIdx, CalfLIdx, CalfRIdx, PelvisIdx;
		DeriveSkeletonAxesAndThighs(RefSkel, RefCS, CharUp, CharLeft, CharFwd, ThighLIdx, ThighRIdx, CalfLIdx, CalfRIdx, PelvisIdx);

		// Pre-resolve any external IKRetarget / CopyPoseFromMesh animation driver so cross-skeleton clips
		// (e.g., Mannequin/Mixamo walk clip driving a MetaHuman BlendableBody) validate against the driver's skeleton!
		USkeletalMeshComponent* PrePoseTargetComp = Cast<USkeletalMeshComponent>(OptionalUnderlyingBodyComponent);
		if (!IsValid(PrePoseTargetComp) && ClothSkinned)
		{
			PrePoseTargetComp = Cast<USkeletalMeshComponent>(FindCompanionBodySkinnedComponent(ClothSkinned));
		}
		if (!IsValid(PrePoseTargetComp))
		{
			PrePoseTargetComp = ClothComp;
		}
		USkeletalMeshComponent* PreResolvedDriverComp = IsValid(PrePoseTargetComp)
			? ResolveExternalAnimationDriverComponent(PrePoseTargetComp, Config.OptionalAnimationDriverComponent)
			: nullptr;
		const bool bHasPreExternalDriver = (IsValid(PreResolvedDriverComp) &&
			PreResolvedDriverComp != ClothComp && PreResolvedDriverComp->GetSkeletalMeshAsset() != nullptr);
		TWeakObjectPtr<USkeletalMeshComponent> WeakPreExternalDriver(bHasPreExternalDriver ? PreResolvedDriverComp : nullptr);
		TWeakObjectPtr<USkeletalMeshComponent> WeakPrePoseTarget(PrePoseTargetComp);
		TWeakObjectPtr<USkinnedMeshComponent> WeakClothSkinned(ClothSkinned);

		// Determine active pose CS (optional animation asset -> live component pose -> RefCS)
		// Keep cloth geometry and thigh bones strictly pose-matched:
		//  - When OptionalAnimationAsset is provided, sample it at mid-clip (0.5 * PlayLength), skip unrelated live
		//    FClothSimulData from ClothComp's arbitrary live frame, and LBS-skin PhysMesh.Vertices into EvalPoseCS.
		//  - When OptionalAnimationAsset is omitted on ClothComp, use live FClothSimulData matched to LiveCS, or
		//    LBS-skin paused PhysMesh.Vertices into LiveCS so cloth and thighs ALWAYS share the exact same pose!
		TArray<FTransform> EvalPoseCS = RefCS;
		bool bHasExplicitAnimPose = false;
		bool bCrossSkelNeedsLiveRetargetPose = false;
		bool bCapturedLiveRetargetPose = false;
		bool bPoseDiffersFromRef = false;
		if (OptionalAnimationAsset != nullptr)
		{
			const float SampleT = IsValid(OptionalAnimationAsset) ? (FMath::Max(OptionalAnimationAsset->GetPlayLength(), 0.0f) * 0.5f) : 0.0f;
			const bool bDirectClothEvalOk = (ClothMesh != nullptr) && TryEvaluateAnimPoseCS(ClothMesh, OptionalAnimationAsset, SampleT, RefCS, EvalPoseCS);
			if (!bDirectClothEvalOk)
			{
				bool bCrossSkelDriverEvalOk = false;
				USkeletalMeshComponent* CrossEvalComp = bHasPreExternalDriver ? PreResolvedDriverComp : PrePoseTargetComp;
				if (IsValid(CrossEvalComp) && CrossEvalComp->GetSkeletalMeshAsset() != nullptr &&
					ClothSkinned != nullptr && Config.bStepLiveClothForAnimation &&
					ClothSkinned->IsRegistered() && IsValid(ClothSkinned->GetWorld()) &&
					(!ClothComp || !ClothComp->bDisableClothSimulation))
				{
					USkeletalMesh* DrvMesh = CrossEvalComp->GetSkeletalMeshAsset();
					const FReferenceSkeleton& DrvRef = DrvMesh->GetRefSkeleton();
					TArray<FTransform> DrvRefCS;
					DrvRefCS.SetNum(DrvRef.GetNum());
					const TArray<FTransform>& DrvLocal = DrvRef.GetRefBonePose();
					for (int32 db = 0; db < DrvRef.GetNum(); ++db)
					{
						const int32 DP = DrvRef.GetParentIndex(db);
						DrvRefCS[db] = (DP != INDEX_NONE && DP < db && DrvLocal.IsValidIndex(db))
							? (DrvLocal[db] * DrvRefCS[DP])
							: (DrvLocal.IsValidIndex(db) ? DrvLocal[db] : FTransform::Identity);
						DrvRefCS[db].NormalizeRotation();
					}
					TArray<FTransform> DrvEvalCS;
					bCrossSkelDriverEvalOk = TryEvaluateAnimPoseCS(DrvMesh, OptionalAnimationAsset, SampleT, DrvRefCS, DrvEvalCS);
				}
				if (!bCrossSkelDriverEvalOk)
				{
					return FailClosed(
						TEXT("CLOTH_SOLVER_UNREADABLE_ANIMATION"),
						FString::Printf(TEXT("Requested OptionalAnimationAsset %s cannot be evaluated on %s (montages, additive clips, CDOs, and incompatible skeletons are unsupported)."),
							IsValid(OptionalAnimationAsset) ? *OptionalAnimationAsset->GetName() : TEXT("<invalid>"),
							*ClothSkinnedAsset->GetName()));
				}
				bCrossSkelNeedsLiveRetargetPose = !bIsDataflowChaosCloth;
			}
			bHasExplicitAnimPose = true;
			bPoseDiffersFromRef = true;
		}
		else if (ClothSkinned)
		{
			if (ClothComp && ClothMesh)
			{
				TArray<FTransform> LiveCS;
				if (TryGetLivePoseCS(ClothComp, ClothMesh, RefCS, LiveCS))
				{
					EvalPoseCS = MoveTemp(LiveCS);
					bPoseDiffersFromRef = true;
				}
			}
			// UE 5.9 modular Chaos Cloth outfits cannot use LeaderPoseComponent (which disables TickClothing);
			// when they follow OptionalUnderlyingBodyComponent via CopyPoseFromMesh or lack posed lower-limb bones,
			// supplement any unposed Pelvis/Thigh/Calf/UpperArm transforms from OptionalUnderlyingBodyComponent in ClothSkinned CS!
			const USkinnedMeshComponent* BodyPoseComp = Cast<USkinnedMeshComponent>(OptionalUnderlyingBodyComponent);
			if (!BodyPoseComp && PrePoseTargetComp && PrePoseTargetComp != ClothSkinned)
			{
				BodyPoseComp = PrePoseTargetComp;
			}
			if (BodyPoseComp)
			{
				if (const USkeletalMesh* BodyPoseMesh = Cast<USkeletalMesh>(BodyPoseComp->GetSkinnedAsset()))
				{
					const FReferenceSkeleton& BodyRefSkel = BodyPoseMesh->GetRefSkeleton();
					const int32 NumBodyB = BodyRefSkel.GetNum();
					TArray<FTransform> BodyRefCS;
					BodyRefCS.SetNum(NumBodyB);
					const TArray<FTransform>& BodyRefLocal = BodyRefSkel.GetRefBonePose();
					for (int32 bb = 0; bb < NumBodyB; ++bb)
					{
						const int32 BP = BodyRefSkel.GetParentIndex(bb);
						BodyRefCS[bb] = (BP != INDEX_NONE && BP < bb && BodyRefLocal.IsValidIndex(bb))
							? (BodyRefLocal[bb] * BodyRefCS[BP])
							: (BodyRefLocal.IsValidIndex(bb) ? BodyRefLocal[bb] : FTransform::Identity);
						BodyRefCS[bb].NormalizeRotation();
					}
					TArray<FTransform> BodyLiveCS;
					if (TryGetLivePoseCS(BodyPoseComp, BodyPoseMesh, BodyRefCS, BodyLiveCS))
					{
						double ClothThighSplit = 0.0;
						if (ThighLIdx != INDEX_NONE && ThighRIdx != INDEX_NONE)
						{
							const FVector HL = EvalPoseCS[ThighLIdx].GetLocation();
							const FVector HR = EvalPoseCS[ThighRIdx].GetLocation();
							const FVector KL = (CalfLIdx != INDEX_NONE) ? EvalPoseCS[CalfLIdx].GetLocation() : HL;
							const FVector KR = (CalfRIdx != INDEX_NONE) ? EvalPoseCS[CalfRIdx].GetLocation() : HR;
							ClothThighSplit = FMath::Abs(FVector::DotProduct(0.5 * (HL + KL) - 0.5 * (HR + KR), CharFwd));
						}
						if (!bPoseDiffersFromRef || ClothThighSplit < 0.5)
						{
							const FTransform BodyToClothCS = BodyPoseComp->GetComponentTransform().GetRelativeTransform(ClothSkinned->GetComponentTransform());
							if (!BodyToClothCS.ContainsNaN())
							{
								const TArray<FTransform>& ClothRefLocal = RefSkel.GetRefBonePose();
								for (int32 cb = 0; cb < NumBones; ++cb)
								{
									const int32 BodyBoneIdx = BodyRefSkel.FindBoneIndex(RefSkel.GetBoneName(cb));
									if (BodyLiveCS.IsValidIndex(BodyBoneIdx) && !BodyLiveCS[BodyBoneIdx].ContainsNaN())
									{
										FTransform MappedTM = BodyLiveCS[BodyBoneIdx] * BodyToClothCS;
										MappedTM.NormalizeRotation();
										if (!MappedTM.ContainsNaN())
										{
											EvalPoseCS[cb] = MappedTM;
											if (FVector::DistSquared(MappedTM.GetLocation(), RefCS[cb].GetLocation()) > 0.25 ||
												MappedTM.GetRotation().AngularDistance(RefCS[cb].GetRotation()) > FMath::DegreesToRadians(3.0))
											{
												bPoseDiffersFromRef = true;
											}
											continue;
										}
									}
									// Propagate garment-only child bones (e.g. skirt_hem_ctrl, sash_01, pp_*) from posed parent
									const int32 P = RefSkel.GetParentIndex(cb);
									if (P != INDEX_NONE && P < cb && ClothRefLocal.IsValidIndex(cb))
									{
										EvalPoseCS[cb] = ClothRefLocal[cb] * EvalPoseCS[P];
										EvalPoseCS[cb].NormalizeRotation();
									}
								}
							}
						}
					}
				}
			}
		}

		// Precompute RefCS^-1 * EvalPoseCS skinning matrices for LBS-posing compiled sim meshes when live sim data is absent
		TArray<FMatrix44f> RefToEvalMats;
		if (bPoseDiffersFromRef && NumBones > 0 && EvalPoseCS.Num() == NumBones)
		{
			RefToEvalMats.Init(FMatrix44f::Identity, NumBones);
			for (int32 b = 0; b < NumBones; ++b)
			{
				const FMatrix RefMat = RefCS[b].ToMatrixWithScale();
				const double RefDet = RefMat.Determinant();
				if (FMath::IsFinite(RefDet) && FMath::Abs(RefDet) > 1.0e-12)
				{
					const FMatrix SkinM = RefMat.Inverse() * EvalPoseCS[b].ToMatrixWithScale();
					if (!SkinM.ContainsNaN())
					{
						RefToEvalMats[b] = FMatrix44f(SkinM);
					}
				}
			}
		}

		// 1. Audit compiled UClothingAssetCommon assets bound to ClothMesh
		// Preserve exact MeshClothingAssets index because UE 5.9 USkeletalMeshComponent::RecreateClothingActors()
		// (SkeletalMeshComponentPhysics.cpp:3168-3184) keys GetCurrentClothingData_AnyThread() by raw MeshClothingAssets index!
		TArray<TPair<int32, UClothingAssetCommon*>> CommonAssets;
		static const TArray<TObjectPtr<UClothingAssetBase>> EmptyMeshClothes;
		const TArray<TObjectPtr<UClothingAssetBase>>& MeshClothes = ClothMesh ? ClothMesh->GetMeshClothingAssets() : EmptyMeshClothes;
		for (int32 RawIdx = 0; RawIdx < MeshClothes.Num(); ++RawIdx)
		{
			if (UClothingAssetCommon* Common = Cast<UClothingAssetCommon>(MeshClothes[RawIdx].Get()))
			{
				if (Common->LodData.Num() > 0)
				{
					CommonAssets.Emplace(RawIdx, Common);
				}
			}
		}

		// Hold weak pointers across animated live-cloth stepping and optional GPU captures so no raw UObject* can dangle!
		TWeakObjectPtr<USkeletalMeshComponent> WeakClothComp(ClothComp);
		TWeakObjectPtr<UObject> WeakBodyObj(OptionalUnderlyingBodyComponent);

		// Read live FClothSimulData if available on ClothComp.
		// When OptionalAnimationAsset is supplied on a live registered ClothComp and Config.bStepLiveClothForAnimation
		// is true, smoothly scrub & tick Chaos Cloth to SampleT (restoring animation & cloth cleanly via ON_SCOPE_EXIT)
		// so animated cloth audits inspect LIVE simulated cloth (LiveSim=1) instead of rigid un-simulated LBS stretching!
		TMap<int32, FClothSimulData> LiveSimDataCopy;
		if (ClothComp && !bHasExplicitAnimPose)
		{
			const TMap<int32, FClothSimulData>& SimMap = ClothComp->GetCurrentClothingData_AnyThread();
			for (const auto& KV : SimMap)
			{
				if (KV.Value.Positions.Num() >= 3)
				{
					LiveSimDataCopy.Add(KV.Key, KV.Value);
				}
			}
		}
		else if (ClothComp && bHasExplicitAnimPose && Config.bStepLiveClothForAnimation &&
			CommonAssets.Num() > 0 && ClothComp->IsRegistered() && IsValid(ClothComp->GetWorld()) &&
			!ClothComp->bDisableClothSimulation && IsValid(OptionalAnimationAsset))
		{
			USkeletalMeshComponent* PoseTargetComp = Cast<USkeletalMeshComponent>(OptionalUnderlyingBodyComponent);
			if (!IsValid(PoseTargetComp))
			{
				PoseTargetComp = Cast<USkeletalMeshComponent>(FindCompanionBodySkinnedComponent(ClothComp));
			}
			if (!IsValid(PoseTargetComp))
			{
				PoseTargetComp = ClothComp;
			}
			TArray<USkeletalMeshComponent*> IntermediateAnimComps;
			USkeletalMeshComponent* AnimDriver = ResolveExternalAnimationDriverComponent(PoseTargetComp, Config.OptionalAnimationDriverComponent, &IntermediateAnimComps);
			const bool bHasExternalDriver = (IsValid(AnimDriver) && AnimDriver != PoseTargetComp);
			TArray<TWeakObjectPtr<USkeletalMeshComponent>> WeakIntermediateComps;
			TArray<FScopedSkeletalAuditGuard> IntermediateGuards;
			for (USkeletalMeshComponent* IC : IntermediateAnimComps)
			{
				if (IsValid(IC) && IC != AnimDriver && IC != PoseTargetComp && IC != ClothComp)
				{
					WeakIntermediateComps.Add(IC);
					FSkeletalAuditGuardOptions IOpts;
					IOpts.bEnableEditorAnimation = true;
					IOpts.bForceEnableAnimation = true;
					IntermediateGuards.Emplace(IC, IOpts);
				}
			}
			const bool bClothHasAnimBlueprint = (ClothComp->GetAnimationMode() == EAnimationMode::AnimationBlueprint &&
				(ClothComp->GetAnimInstance() != nullptr || ClothComp->GetAnimClass() != nullptr));
			const bool bScrubClothDirect = (ClothComp != PoseTargetComp && ClothComp != AnimDriver && !ClothComp->LeaderPoseComponent.IsValid() &&
				!bClothHasAnimBlueprint);

			const EAnimationMode::Type PrevDriverMode = AnimDriver->GetAnimationMode();
			const FSingleAnimationPlayData PrevDriverData = AnimDriver->AnimationData;
			UAnimSingleNodeInstance* PrevDriverSNI = (PrevDriverMode == EAnimationMode::AnimationSingleNode) ? AnimDriver->GetSingleNodeInstance() : nullptr;
			const bool bHadDriverSNI = (PrevDriverSNI != nullptr);
			TWeakObjectPtr<UAnimationAsset> PrevDriverAnim = PrevDriverSNI ? PrevDriverSNI->GetCurrentAsset() : PrevDriverData.AnimToPlay.Get();
			const float PrevDriverTime = PrevDriverSNI ? PrevDriverSNI->GetCurrentTime() : PrevDriverData.SavedPosition;
			const bool bPrevDriverPlaying = PrevDriverSNI ? PrevDriverSNI->IsPlaying() : PrevDriverData.bSavedPlaying;
			const bool bPrevDriverLooping = PrevDriverSNI ? PrevDriverSNI->IsLooping() : PrevDriverData.bSavedLooping;
			const float PrevDriverRate = PrevDriverSNI ? PrevDriverSNI->GetPlayRate() : PrevDriverData.SavedPlayRate;

			const EAnimationMode::Type PrevClothMode = ClothComp->GetAnimationMode();
			const FSingleAnimationPlayData PrevClothData = ClothComp->AnimationData;
			UAnimSingleNodeInstance* PrevClothSNI = (PrevClothMode == EAnimationMode::AnimationSingleNode) ? ClothComp->GetSingleNodeInstance() : nullptr;
			const bool bHadClothSNI = (PrevClothSNI != nullptr);
			TWeakObjectPtr<UAnimationAsset> PrevClothAnim = PrevClothSNI ? PrevClothSNI->GetCurrentAsset() : PrevClothData.AnimToPlay.Get();
			const float PrevClothTime = PrevClothSNI ? PrevClothSNI->GetCurrentTime() : PrevClothData.SavedPosition;
			const bool bPrevClothPlaying = PrevClothSNI ? PrevClothSNI->IsPlaying() : PrevClothData.bSavedPlaying;
			const bool bPrevClothLooping = PrevClothSNI ? PrevClothSNI->IsLooping() : PrevClothData.bSavedLooping;
			const float PrevClothRate = PrevClothSNI ? PrevClothSNI->GetPlayRate() : PrevClothData.SavedPlayRate;

			FSkeletalAuditGuardOptions DriverGuardOpts;
			DriverGuardOpts.bEnableEditorAnimation = true;
			DriverGuardOpts.bEnableEditorCloth = (AnimDriver == ClothComp);
			DriverGuardOpts.bForceEnableAnimation = true;
			DriverGuardOpts.bCreateTempClothActorsIfNeeded = (AnimDriver == ClothComp);
			DriverGuardOpts.bRecreateClothOnRestore = (AnimDriver == ClothComp);
			FScopedSkeletalAuditGuard DriverGuard(AnimDriver, DriverGuardOpts);

			FSkeletalAuditGuardOptions PoseTargetGuardOpts;
			PoseTargetGuardOpts.bEnableEditorAnimation = true;
			PoseTargetGuardOpts.bEnableEditorCloth = (PoseTargetComp == ClothComp);
			PoseTargetGuardOpts.bForceEnableAnimation = true;
			PoseTargetGuardOpts.bCreateTempClothActorsIfNeeded = (PoseTargetComp == ClothComp);
			PoseTargetGuardOpts.bRecreateClothOnRestore = (PoseTargetComp == ClothComp);
			FScopedSkeletalAuditGuard PoseTargetGuard;
			if (bHasExternalDriver && PoseTargetComp != ClothComp)
			{
				PoseTargetGuard.Attach(PoseTargetComp, PoseTargetGuardOpts);
			}

			FSkeletalAuditGuardOptions ClothGuardOpts;
			ClothGuardOpts.bEnableEditorAnimation = true;
			ClothGuardOpts.bEnableEditorCloth = true;
			ClothGuardOpts.bForceEnableAnimation = bScrubClothDirect ||
				bClothHasAnimBlueprint ||
				(bHasExternalDriver && PoseTargetComp == ClothComp) ||
				ClothComp->GetAnimInstance() != nullptr || ClothComp->GetPostProcessInstance() != nullptr;
			ClothGuardOpts.bCreateTempClothActorsIfNeeded = true;
			ClothGuardOpts.bRecreateClothOnRestore = true;
			FScopedSkeletalAuditGuard ClothGuard;
			if (ClothComp != AnimDriver)
			{
				ClothGuard.Attach(ClothComp, ClothGuardOpts);
			}

			UPhysicsAsset* TempAddedPA = nullptr;
			if (ClothComp != PoseTargetComp && ClothComp->GetClothCollisionSources().Num() == 0 && IsValid(PoseTargetComp->GetPhysicsAsset()))
			{
				TempAddedPA = PoseTargetComp->GetPhysicsAsset();
				ClothComp->AddClothCollisionSource(PoseTargetComp, TempAddedPA);
				ClothComp->UpdateClothTransform();
			}

			FScopedIntCVarOverrides ScopedClothSync(/*bInFlushBeforeAndAfter=*/false);
			ScopedClothSync.OverrideInt(TEXT("p.ChaosCloth.UseTimeStepSmoothing"), 0);
			ScopedClothSync.OverrideInt(TEXT("p.ClothPhysics.WaitForParallelClothTask"), 0);

			TWeakObjectPtr<USkeletalMeshComponent> WeakDriver(AnimDriver);
			TWeakObjectPtr<USkeletalMeshComponent> WeakPoseTarget(PoseTargetComp);
			TWeakObjectPtr<USkeletalMeshComponent> WeakCloth(ClothComp);
			TWeakObjectPtr<USkeletalMeshComponent> WeakExplicitDriver(Config.OptionalAnimationDriverComponent);
			TWeakObjectPtr<UPhysicsAsset> WeakTempPA(TempAddedPA);
			TWeakObjectPtr<UWorld> WeakWorld(ClothComp->GetWorld());
			FScopedCompanionFaceSync CompanionFaceSync(PoseTargetComp, AnimDriver, &IntermediateAnimComps, ClothComp);

			ON_SCOPE_EXIT
			{
				if (USkeletalMeshComponent* C = WeakCloth.Get(); IsValid(C))
				{
					C->WaitForExistingParallelClothSimulation_GameThread();
					if (UPhysicsAsset* PA = WeakTempPA.Get(); IsValid(PA) && WeakPoseTarget.IsValid())
					{
						C->RemoveClothCollisionSource(WeakPoseTarget.Get(), PA);
					}
				}
				auto RestoreAnimComp = [](USkeletalMeshComponent* C, EAnimationMode::Type Mode, const FSingleAnimationPlayData& Data,
					bool bHadSNI, UAnimationAsset* Asset, float Time, bool bPlay, bool bLoop, float Rate)
				{
					if (!IsValid(C)) return;
					if (Mode == EAnimationMode::AnimationSingleNode)
					{
						C->SetAnimationMode(EAnimationMode::AnimationSingleNode);
						C->AnimationData = Data;
						C->SetAnimation(bHadSNI ? Asset : Data.AnimToPlay.Get());
						C->SetPlayRate(Rate);
						C->SetPosition(Time, false);
						if (bPlay) C->Play(bLoop);
						else C->Stop();
					}
					else
					{
						C->AnimationData = Data;
						C->SetAnimationMode(Mode);
					}
					C->TickAnimation(0.0f, false);
					C->RefreshBoneTransforms(nullptr);
					FinalizeBoneTransformsAndRefreshFollowers(C, /*bMarkRenderDirty=*/true);
				};
				RestoreAnimComp(WeakDriver.Get(), PrevDriverMode, PrevDriverData, bHadDriverSNI, PrevDriverAnim.Get(), PrevDriverTime, bPrevDriverPlaying, bPrevDriverLooping, PrevDriverRate);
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
					if (USkeletalMeshComponent* P = WeakPoseTarget.Get(); IsValid(P))
					{
						P->TickAnimation(0.0f, false);
						if (USkeletalMeshComponent* P2 = WeakPoseTarget.Get(); IsValid(P2))
						{
							P2->RefreshBoneTransforms(nullptr);
							if (USkeletalMeshComponent* P3 = WeakPoseTarget.Get(); IsValid(P3))
							{
								FinalizeBoneTransformsAndRefreshFollowers(P3, /*bMarkRenderDirty=*/true);
							}
						}
					}
				}
				CompanionFaceSync.SyncPoseFromBody(/*bMarkRenderDirty=*/true);
				if (bScrubClothDirect)
				{
					RestoreAnimComp(WeakCloth.Get(), PrevClothMode, PrevClothData, bHadClothSNI, PrevClothAnim.Get(), PrevClothTime, bPrevClothPlaying, bPrevClothLooping, PrevClothRate);
				}
				else if (USkeletalMeshComponent* CAnimBp = WeakCloth.Get();
					IsValid(CAnimBp) && CAnimBp != WeakPoseTarget.Get() && CAnimBp != WeakDriver.Get() &&
					!CAnimBp->LeaderPoseComponent.IsValid() &&
					(CAnimBp->GetAnimInstance() != nullptr || CAnimBp->GetPostProcessInstance() != nullptr))
				{
					// Re-evaluate CopyPoseFromMesh cloth garment back onto restored Body BEFORE cloth reset!
					CAnimBp->TickAnimation(0.0f, false);
					if (USkeletalMeshComponent* CAnimBp2 = WeakCloth.Get(); IsValid(CAnimBp2))
					{
						CAnimBp2->RefreshBoneTransforms(nullptr);
						if (USkeletalMeshComponent* CAnimBp3 = WeakCloth.Get(); IsValid(CAnimBp3))
						{
							FinalizeBoneTransformsAndRefreshFollowers(CAnimBp3, /*bMarkRenderDirty=*/true);
						}
					}
				}
				if (USkinnedMeshComponent* CReset = WeakCloth.Get(); IsValid(CReset))
				{
					ResetClothSimulationAfterPoseRestore(CReset);
				}
				if (UWorld* W = WeakWorld.Get(); IsValid(W))
				{
					W->SendAllEndOfFrameUpdates();
				}
			};

			TArray<FTransform> PoseRefCS;
			if (IsValid(PoseTargetComp) && PoseTargetComp != ClothComp && PoseTargetComp->GetSkeletalMeshAsset())
			{
				const FReferenceSkeleton& PoseRef = PoseTargetComp->GetSkeletalMeshAsset()->GetRefSkeleton();
				PoseRefCS.SetNum(PoseRef.GetNum());
				const TArray<FTransform>& PoseRefLocal = PoseRef.GetRefBonePose();
				for (int32 bb = 0; bb < PoseRef.GetNum(); ++bb)
				{
					const int32 BP = PoseRef.GetParentIndex(bb);
					PoseRefCS[bb] = (BP != INDEX_NONE && BP < bb && PoseRefLocal.IsValidIndex(bb))
						? (PoseRefLocal[bb] * PoseRefCS[BP])
						: (PoseRefLocal.IsValidIndex(bb) ? PoseRefLocal[bb] : FTransform::Identity);
					PoseRefCS[bb].NormalizeRotation();
				}
			}

			TArray<FTransform> PreDriverCS, PreClothCS, PrePoseCS;
			TArray<FTransform> T0DriverCS, T0ClothCS, T0PoseCS;
			bool bDriverMovedDuringWalk = false;
			bool bClothMovedDuringWalk = false;
			bool bPoseMovedDuringWalk = false;
			bool bDriverChangedFromPreStep = false;
			bool bClothChangedFromPreStep = false;
			bool bPoseChangedFromPreStep = false;

			auto SnapshotChain = [&](TArray<FTransform>& OutDrv, TArray<FTransform>& OutCl, TArray<FTransform>& OutPo)
			{
				OutDrv.Reset();
				OutCl.Reset();
				OutPo.Reset();
				if (USkeletalMeshComponent* D = WeakDriver.Get(); IsValid(D) && D->GetNumComponentSpaceTransforms() > 0)
				{
					OutDrv = D->GetComponentSpaceTransforms();
				}
				if (USkeletalMeshComponent* C = WeakCloth.Get(); IsValid(C))
				{
					if (!TryGetLivePoseCS(C, ClothMesh, RefCS, OutCl, /*bRequireNonRef=*/false))
					{
						OutCl.Reset();
					}
				}
				if (USkeletalMeshComponent* P = WeakPoseTarget.Get(); IsValid(P) && P != WeakCloth.Get() && P->GetSkeletalMeshAsset() && PoseRefCS.Num() > 0)
				{
					if (!TryGetLivePoseCS(P, P->GetSkeletalMeshAsset(), PoseRefCS, OutPo, /*bRequireNonRef=*/false))
					{
						OutPo.Reset();
					}
				}
			};
			// Snapshot BEFORE InitScrub resets AnimDriver from AnimationBlueprint -> AnimationSingleNode.
			if (bCrossSkelNeedsLiveRetargetPose)
			{
				SnapshotChain(PreDriverCS, PreClothCS, PrePoseCS);
			}

			auto InitScrub = [&](USkeletalMeshComponent* C)
			{
				if (!IsValid(C)) return;
				C->SetAnimationMode(EAnimationMode::AnimationSingleNode);
				if (C->GetSingleNodeInstance() == nullptr) C->InitAnim(true);
				C->SetAnimation(OptionalAnimationAsset);
				C->Stop();
			};
			auto EnsureAnimInstanceIfBlueprint = [](USkeletalMeshComponent* C)
			{
				if (IsValid(C) && !C->LeaderPoseComponent.IsValid() &&
					C->GetAnimationMode() == EAnimationMode::AnimationBlueprint &&
					C->GetAnimClass() != nullptr && C->GetAnimInstance() == nullptr)
				{
					C->InitAnim(false);
				}
			};
			InitScrub(AnimDriver);
			for (const TWeakObjectPtr<USkeletalMeshComponent>& WeakIC : WeakIntermediateComps)
			{
				EnsureAnimInstanceIfBlueprint(WeakIC.Get());
			}
			if (bHasExternalDriver)
			{
				EnsureAnimInstanceIfBlueprint(WeakPoseTarget.Get());
			}
			if (bScrubClothDirect) InitScrub(ClothComp);
			else EnsureAnimInstanceIfBlueprint(WeakCloth.Get());

			const float TargetSampleT = FMath::Max(OptionalAnimationAsset->GetPlayLength(), 0.0f) * 0.5f;
			const float SafeRateScale = GetSafeAnimRateScale(OptionalAnimationAsset);
			const float WallSpanSec = FMath::Max(TargetSampleT / SafeRateScale, 1.0f / 60.0f);
			constexpr float StepDt = 1.0f / 60.0f;
			const int32 WarmSteps = 15;
			const int32 WalkSteps = FMath::Clamp(FMath::CeilToInt32(WallSpanSec / StepDt), 1, 240);

			auto StepOnce = [&](float TSec)
			{
				USkeletalMeshComponent* D = WeakDriver.Get();
				if (!IsValid(D) || !WeakCloth.IsValid()) return;
				D->SetPosition(TSec, false);
				D->TickAnimation(StepDt, false);
				if (!WeakDriver.IsValid()) return;
				D->RefreshBoneTransforms(nullptr);
				if (!WeakDriver.IsValid()) return;
				D->UpdateComponentToWorld();
				FinalizeBoneTransformsAndRefreshFollowers(D, /*bMarkRenderDirty=*/false);
				if (!WeakDriver.IsValid()) return;

				for (const TWeakObjectPtr<USkeletalMeshComponent>& WeakIC : WeakIntermediateComps)
				{
					if (USkeletalMeshComponent* IC = WeakIC.Get(); IsValid(IC))
					{
						IC->TickAnimation(StepDt, false);
						if (!WeakIC.IsValid()) return;
						IC->RefreshBoneTransforms(nullptr);
						if (!WeakIC.IsValid()) return;
						IC->UpdateComponentToWorld();
						FinalizeBoneTransformsAndRefreshFollowers(IC, /*bMarkRenderDirty=*/false);
						if (!WeakIC.IsValid()) return;
					}
				}

				if (bHasExternalDriver)
				{
					if (USkeletalMeshComponent* P = WeakPoseTarget.Get(); IsValid(P))
					{
						P->TickAnimation(StepDt, false);
						if (!WeakPoseTarget.IsValid()) return;
						P->RefreshBoneTransforms(nullptr);
						if (!WeakPoseTarget.IsValid()) return;
						P->UpdateComponentToWorld();
						FinalizeBoneTransformsAndRefreshFollowers(P, /*bMarkRenderDirty=*/false);
						if (!WeakPoseTarget.IsValid()) return;
					}
				}
				if (WeakPoseTarget.IsValid())
				{
					CompanionFaceSync.SyncPoseFromBody(/*bMarkRenderDirty=*/false);
					if (USkeletalMeshComponent* HelperOwnerComp = WeakPoseTarget.Get(); IsValid(HelperOwnerComp))
					{
						TickActorNonSkeletalHelperComponents(HelperOwnerComp->GetOwner(), StepDt);
					}
				}
				USkeletalMeshComponent* PFinal = WeakPoseTarget.Get();
				USkeletalMeshComponent* C = WeakCloth.Get();
				if (!IsValid(C)) return;
				if (C != PFinal && C != WeakDriver.Get())
				{
					if (bScrubClothDirect)
					{
						C->SetPosition(TSec, false);
						C->TickAnimation(StepDt, false);
						if (!WeakCloth.IsValid()) return;
						C->RefreshBoneTransforms(nullptr);
						if (!WeakCloth.IsValid()) return;
						C->UpdateComponentToWorld();
						C->FinalizeBoneTransform();
					}
					else if (C->GetAnimInstance() != nullptr || C->GetPostProcessInstance() != nullptr)
					{
						C->TickAnimation(StepDt, false);
						if (!WeakCloth.IsValid()) return;
						C->RefreshBoneTransforms(nullptr);
						if (!WeakCloth.IsValid()) return;
						C->UpdateComponentToWorld();
						C->FinalizeBoneTransform();
					}
				}
				C = WeakCloth.Get();
				if (IsValid(C) && C->GetClothingSimulationInteractor() != nullptr)
				{
					C->TickClothing(StepDt, C->ClothTickFunction);
					if (WeakCloth.IsValid())
					{
						C->WaitForExistingParallelClothSimulation_GameThread();
					}
				}
			};

			auto CheckPreStepDelta = [&](const TArray<FTransform>& CurDrv, const TArray<FTransform>& CurCl, const TArray<FTransform>& CurPo)
			{
				if (PreDriverCS.Num() > 0 && CurDrv.Num() > 0 && DoPosesDiffer(PreDriverCS, CurDrv))
				{
					bDriverChangedFromPreStep = true;
				}
				// Track per-component pre-step deltas strictly against genuinely captured pre-step snapshots.
				if (PreClothCS.Num() > 0 && CurCl.Num() > 0 && DoPosesDiffer(PreClothCS, CurCl))
				{
					bClothChangedFromPreStep = true;
				}
				if (PrePoseCS.Num() > 0 && CurPo.Num() > 0 && DoPosesDiffer(PrePoseCS, CurPo))
				{
					bPoseChangedFromPreStep = true;
				}
			};

			for (int32 w = 0; w < WarmSteps; ++w) StepOnce(0.0f);
			if (bCrossSkelNeedsLiveRetargetPose)
			{
				SnapshotChain(T0DriverCS, T0ClothCS, T0PoseCS);
				CheckPreStepDelta(T0DriverCS, T0ClothCS, T0PoseCS);
			}
			const int32 MidWalkCheckStep = FMath::Max(1, WalkSteps / 2);
			for (int32 s = 1; s <= WalkSteps; ++s)
			{
				const float Alpha = static_cast<float>(s) / static_cast<float>(WalkSteps);
				StepOnce(TargetSampleT * Alpha);
				if (bCrossSkelNeedsLiveRetargetPose && (s == MidWalkCheckStep || s == WalkSteps))
				{
					TArray<FTransform> CurDrv, CurCl, CurPo;
					SnapshotChain(CurDrv, CurCl, CurPo);
					if (T0DriverCS.Num() > 0 && CurDrv.Num() > 0 && DoPosesDiffer(T0DriverCS, CurDrv)) bDriverMovedDuringWalk = true;
					if (T0ClothCS.Num() > 0 && CurCl.Num() > 0 && DoPosesDiffer(T0ClothCS, CurCl)) bClothMovedDuringWalk = true;
					if (T0PoseCS.Num() > 0 && CurPo.Num() > 0 && DoPosesDiffer(T0PoseCS, CurPo)) bPoseMovedDuringWalk = true;
					CheckPreStepDelta(CurDrv, CurCl, CurPo);
				}
			}

			if (USkeletalMeshComponent* C = WeakCloth.Get(); IsValid(C))
			{
				const TMap<int32, FClothSimulData>& SimMap = C->GetCurrentClothingData_AnyThread();
				for (const auto& KV : SimMap)
				{
					if (KV.Value.Positions.Num() >= 3)
					{
						LiveSimDataCopy.Add(KV.Key, KV.Value);
					}
				}
				USkeletalMeshComponent* PostDrv = WeakDriver.Get();
				USkeletalMeshComponent* PostPose = WeakPoseTarget.Get();
				USkeletalMeshComponent* ExplicitDrv = WeakExplicitDriver.Get();
				const bool bExplicitDriverMatch = (PostDrv != nullptr && IsValid(ExplicitDrv) &&
					(ExplicitDrv == PostDrv || ResolveExternalAnimationDriverComponent(ExplicitDrv, nullptr) == PostDrv));
				auto CanCompRetarget = [](const USkeletalMeshComponent* Comp) -> bool
				{
					if (!IsValid(Comp)) return false;
					const USkeletalMeshComponent* EvalComp = Comp;
					if (const USkeletalMeshComponent* Leader = Cast<USkeletalMeshComponent>(Comp->LeaderPoseComponent.Get()); IsValid(Leader))
					{
						EvalComp = Leader;
					}
					return (EvalComp->GetAnimationMode() == EAnimationMode::AnimationBlueprint && EvalComp->GetAnimInstance() != nullptr) ||
						EvalComp->GetPostProcessInstance() != nullptr;
				};
				const bool bClothCanRetarget = CanCompRetarget(C);
				const bool bPoseCanRetarget = CanCompRetarget(PostPose);
				const bool bClothLinkedToDriver = (PostDrv != nullptr) &&
					((C == PostDrv) ||
					 (C->LeaderPoseComponent.Get() == PostDrv) ||
					 (ResolveExternalAnimationDriverComponent(C, nullptr) == PostDrv) ||
					 (bExplicitDriverMatch && bClothCanRetarget));
				const bool bPoseTargetLinkedToDriver = (PostDrv != nullptr && PostPose != nullptr && PostPose != C) &&
					((PostPose == PostDrv) ||
					 (PostPose->LeaderPoseComponent.Get() == PostDrv) ||
					 (ResolveExternalAnimationDriverComponent(PostPose, nullptr) == PostDrv) ||
					 (bExplicitDriverMatch && bPoseCanRetarget));
				const bool bTargetHasVerifiedLink = bClothLinkedToDriver || bPoseTargetLinkedToDriver;
				const bool bLinkedMovedDuringWalk =
					(bClothLinkedToDriver && bClothMovedDuringWalk) ||
					(bPoseTargetLinkedToDriver && bPoseMovedDuringWalk);
				const bool bLinkedPreSnapshotStale =
					bDriverChangedFromPreStep &&
					!(bClothLinkedToDriver && bClothChangedFromPreStep) &&
					!(bPoseTargetLinkedToDriver && bPoseChangedFromPreStep) &&
					((bPoseTargetLinkedToDriver && PrePoseCS.Num() > 0) ||
					 (bClothLinkedToDriver && PreClothCS.Num() > 0));
				const bool bLiveRetargetVerified = !bCrossSkelNeedsLiveRetargetPose ||
					(bTargetHasVerifiedLink &&
						(bDriverMovedDuringWalk ? bLinkedMovedDuringWalk : !bLinkedPreSnapshotStale));
				if ((LiveSimDataCopy.Num() > 0 || bCrossSkelNeedsLiveRetargetPose) && bLiveRetargetVerified)
				{
					const bool bRequireNonRefPose = !bCrossSkelNeedsLiveRetargetPose;
					TArray<FTransform> LiveSteppedCS;
					if (TryGetLivePoseCS(C, ClothMesh, RefCS, LiveSteppedCS, bRequireNonRefPose))
					{
						EvalPoseCS = MoveTemp(LiveSteppedCS);
						bCapturedLiveRetargetPose = true;
					}
					// Re-supplement unposed lower-limb bones from retargeted PoseTarget (Body) in ClothComp CS
					// (never from un-retargeted hidden IKRetarget WeakDriver whose skeleton/proportions differ!)
					if (USkeletalMeshComponent* P = WeakPoseTarget.Get(); IsValid(P) && P != C && P->GetSkeletalMeshAsset())
					{
						const USkeletalMesh* PoseMesh = P->GetSkeletalMeshAsset();
						const FReferenceSkeleton& PoseRef = PoseMesh->GetRefSkeleton();
						if (PoseRefCS.Num() != PoseRef.GetNum())
						{
							PoseRefCS.SetNum(PoseRef.GetNum());
							const TArray<FTransform>& PoseRefLocal = PoseRef.GetRefBonePose();
							for (int32 bb = 0; bb < PoseRef.GetNum(); ++bb)
							{
								const int32 BP = PoseRef.GetParentIndex(bb);
								PoseRefCS[bb] = (BP != INDEX_NONE && BP < bb && PoseRefLocal.IsValidIndex(bb))
									? (PoseRefLocal[bb] * PoseRefCS[BP])
									: (PoseRefLocal.IsValidIndex(bb) ? PoseRefLocal[bb] : FTransform::Identity);
								PoseRefCS[bb].NormalizeRotation();
							}
						}
						TArray<FTransform> PoseLiveCS;
						if (TryGetLivePoseCS(P, PoseMesh, PoseRefCS, PoseLiveCS, bRequireNonRefPose))
						{
							const FTransform PoseToClothCS = P->GetComponentTransform().GetRelativeTransform(C->GetComponentTransform());
							if (!PoseToClothCS.ContainsNaN())
							{
								for (int32 cb = 0; cb < NumBones; ++cb)
								{
									const int32 DB = PoseRef.FindBoneIndex(RefSkel.GetBoneName(cb));
									if (PoseLiveCS.IsValidIndex(DB) && !PoseLiveCS[DB].ContainsNaN() &&
										FVector::DistSquared(EvalPoseCS[cb].GetLocation(), RefCS[cb].GetLocation()) < 0.04)
									{
										FTransform MappedTM = PoseLiveCS[DB] * PoseToClothCS;
										MappedTM.NormalizeRotation();
										if (!MappedTM.ContainsNaN())
										{
											EvalPoseCS[cb] = MappedTM;
											bCapturedLiveRetargetPose = true;
										}
									}
								}
							}
						}
					}
					// Refresh RefToEvalMats from the live stepped pose so rest-vs-live matrices stay exact
					for (int32 b = 0; b < NumBones; ++b)
					{
						const FMatrix RefMat = RefCS[b].ToMatrixWithScale();
						const double RefDet = RefMat.Determinant();
						if (FMath::IsFinite(RefDet) && FMath::Abs(RefDet) > 1.0e-12)
						{
							const FMatrix SkinM = RefMat.Inverse() * EvalPoseCS[b].ToMatrixWithScale();
							if (!SkinM.ContainsNaN())
							{
								RefToEvalMats[b] = FMatrix44f(SkinM);
							}
						}
					}
				}
			}
			ClothComp = WeakClothComp.Get();
			OptionalUnderlyingBodyComponent = WeakBodyObj.Get();
		}

		if (bCrossSkelNeedsLiveRetargetPose && !bCapturedLiveRetargetPose)
		{
			return FailClosed(
				TEXT("CLOTH_SOLVER_UNREADABLE_ANIMATION"),
				FString::Printf(TEXT("Cross-skeleton OptionalAnimationAsset %s on external driver failed to produce a live retargeted pose on %s."),
					IsValid(OptionalAnimationAsset) ? *OptionalAnimationAsset->GetName() : TEXT("<invalid>"),
					*ClothSkinnedAsset->GetName()));
		}

		if (CommonAssets.Num() == 0 && LiveSimDataCopy.Num() == 0 && !bIsDataflowChaosCloth)
		{
			return FailClosed(TEXT("CLOTH_SOLVER_NO_CLOTH_DATA"), FString::Printf(TEXT("No compiled UClothingAssetCommon or active FClothSimulData found on %s."), *Report.TargetName));
		}

		Report.AuditedClothingAssetCount = CommonAssets.Num();
		TArray<FClothSolverOffender> Offenders;
		TArray<FSimPointDot> PinTetherDots;
		TArray<FSimLineSeg> TetherLines;
		TArray<FSimPointDot> FoldDots;

		// Combined geometry for live self-fold, slip, and inter-thigh suction evaluation
		TArray<FVector3f> CombinedRestPos;
		TArray<FVector3f> CombinedLivePos;
		TArray<FVector3f> CombinedNormals;
		TArray<uint32> CombinedIndices;
		TArray<FIntPoint> CombinedTriOwnerAssetLod;
		TArray<bool> CombinedIsDynamic;
		TArray<bool> CombinedIsInnerWall;
		TArray<bool> CombinedHasSelfCollision;
		bool bSawAnyDynamicReflectedConfig = false;
		bool bAllDynamicAssetsUseSelfCollisions = true;
		int32 SelfFoldGashEdgesWithoutSelfCollision = 0;
		struct FCombinedAssetRange
		{
			int32 BaseV = 0;
			int32 NumV = 0;
			int32 ClothLodIdx = 0;
		};
		TMap<int32, FCombinedAssetRange> RawAssetToCombinedRange;
		FBox CombinedBounds(ForceInit);

		const float SafeMaxLimbTetherRatio = FMath::Max(Config.MaxAllowedLimbTetherRatio, 0.005f);
		const float SafeMaxDesyncRatio = FMath::Max(Config.MaxAllowedDoubleWallPinDesyncRatio, 0.005f);
		const float SafeMaxFriction = FMath::Max(Config.MaxAllowedDynamicTissueFriction, 0.05f);
		const float SafeMaxCreaseDeg = FMath::Clamp(Config.MaxAllowedSelfFoldCreaseDeg, 60.0f, 179.0f);

		TMap<FName, int32> GlobalLimbAnchorBoneCounts;
		bool bFlaggedZeroSlackConfig = false;
		bool bAnyAssetFailedLimbTether = false;
		bool bAnyAssetFailedPinDesync = false;
		bool bConsumedAnyLiveSim = false;

		for (int32 AssetListIdx = 0; AssetListIdx < CommonAssets.Num(); ++AssetListIdx)
		{
			const int32 RawAssetIdx = CommonAssets[AssetListIdx].Key;
			const UClothingAssetCommon* Asset = CommonAssets[AssetListIdx].Value;
			// Map owner mesh ActiveLOD through Asset->LodMap when valid (ClothingAsset.h:353), clamping cleanly otherwise.
			int32 ClothLodIdx = FMath::Clamp(Config.ActiveLOD, 0, Asset->LodData.Num() - 1);
			if (Asset->LodMap.IsValidIndex(Config.ActiveLOD) && Asset->LodData.IsValidIndex(Asset->LodMap[Config.ActiveLOD]))
			{
				ClothLodIdx = Asset->LodMap[Config.ActiveLOD];
			}
			Report.EvaluatedLod = ClothLodIdx;
			const FClothPhysicalMeshData& PhysMesh = Asset->LodData[ClothLodIdx].PhysicalMeshData;
			const int32 NumSimV = PhysMesh.Vertices.Num();
			if (NumSimV < 3 || PhysMesh.Indices.Num() < 3) continue;

			// Reflect ChaosClothConfig parameters via zero-link UObject FProperty inspection.
			// Prioritize per-cloth UChaosClothConfig over UChaosClothSharedSimConfig / legacy UClothConfigNv so shared/legacy
			// defaults (e.g. CollisionThickness = 1.0 cm) never overwrite authored ChaosClothConfig values (e.g. 0.40 cm)!
			bool bUseGeodesic = true;
			bool bUseBendingElements = false;
			bool bAssetReflectedChaosConfig = false;
			bool bAssetUseSelfCollisions = false;
			float Friction = -1.0f;
			float CollThickness = -1.0f;
			float TetherScaleLo = -1.0f, TetherScaleHi = -1.0f;
			float TetherStiffLo = -1.0f, TetherStiffHi = -1.0f;
			float EdgeStiffLo = -1.0f, EdgeStiffHi = -1.0f;
			float AreaStiffLo = -1.0f, AreaStiffHi = -1.0f;
			float FlatnessLo = -1.0f, FlatnessHi = -1.0f;
			float AnimDriveConfigLo = -1.0f, AnimDriveConfigHi = -1.0f;

			const UClothConfigBase* PrimaryChaosCfg = nullptr;
			const UClothConfigBase* SharedChaosCfg = nullptr;
			const UClothConfigBase* FallbackCfg = nullptr;
			for (const auto& ConfigKV : Asset->ClothConfigs)
			{
				const UClothConfigBase* CfgObj = ConfigKV.Value.Get();
				if (!CfgObj) continue;
				const FString ClsName = CfgObj->GetClass()->GetName();
				if (ClsName.Contains(TEXT("ChaosClothSharedSimConfig"), ESearchCase::IgnoreCase))
				{
					SharedChaosCfg = CfgObj;
				}
				else if (ClsName.Contains(TEXT("ChaosClothConfig"), ESearchCase::IgnoreCase))
				{
					PrimaryChaosCfg = CfgObj;
				}
				else if (!FallbackCfg)
				{
					FallbackCfg = CfgObj;
				}
			}

			const UClothConfigBase* MatCfg = PrimaryChaosCfg ? PrimaryChaosCfg : FallbackCfg;
			if (MatCfg)
			{
				if (TryReadFloatProperty(MatCfg, TEXT("FrictionCoefficient"), Friction))
				{
					Report.bReflectedChaosConfig = true;
					bAssetReflectedChaosConfig = true;
					Report.ReflectedFrictionCoefficient = FMath::Max(Report.ReflectedFrictionCoefficient, Friction);
				}
				if (TryReadFloatProperty(MatCfg, TEXT("CollisionThickness"), CollThickness))
				{
					Report.ReflectedCollisionThicknessCm = FMath::Max(Report.ReflectedCollisionThicknessCm, CollThickness);
				}
				if (TryReadWeightedValueLowHigh(MatCfg, TEXT("TetherScale"), TetherScaleLo, TetherScaleHi))
				{
					Report.ReflectedTetherScaleLow = (Report.ReflectedTetherScaleLow < 0.0f)
						? TetherScaleLo
						: FMath::Min(Report.ReflectedTetherScaleLow, TetherScaleLo);
				}
				if (TryReadWeightedValueLowHigh(MatCfg, TEXT("TetherStiffness"), TetherStiffLo, TetherStiffHi))
				{
					Report.ReflectedTetherStiffnessLow = FMath::Max(Report.ReflectedTetherStiffnessLow, TetherStiffLo);
				}
				TryReadWeightedValueLowHigh(MatCfg, TEXT("EdgeStiffnessWeighted"), EdgeStiffLo, EdgeStiffHi);
				TryReadWeightedValueLowHigh(MatCfg, TEXT("AreaStiffnessWeighted"), AreaStiffLo, AreaStiffHi);
				if (TryReadWeightedValueLowHigh(MatCfg, TEXT("FlatnessRatio"), FlatnessLo, FlatnessHi))
				{
					Report.ReflectedFlatnessRatioLow = FMath::Max(Report.ReflectedFlatnessRatioLow, FlatnessLo);
				}
				TryReadWeightedValueLowHigh(MatCfg, TEXT("AnimDriveStiffness"), AnimDriveConfigLo, AnimDriveConfigHi);
				if (const FBoolProperty* GeoP = FindFProperty<FBoolProperty>(MatCfg->GetClass(), TEXT("bUseGeodesicDistance")))
				{
					bUseGeodesic = GeoP->GetPropertyValue_InContainer(MatCfg);
				}
				if (const FBoolProperty* BendP = FindFProperty<FBoolProperty>(MatCfg->GetClass(), TEXT("bUseBendingElements")))
				{
					bUseBendingElements = BendP->GetPropertyValue_InContainer(MatCfg);
				}
				if (const FBoolProperty* SelfCollP = FindFProperty<FBoolProperty>(MatCfg->GetClass(), TEXT("bUseSelfCollisions")))
				{
					Report.bReflectedChaosConfig = true;
					bAssetReflectedChaosConfig = true;
					if (SelfCollP->GetPropertyValue_InContainer(MatCfg)) bAssetUseSelfCollisions = true;
				}
				if (const FBoolProperty* SelfSphereP = FindFProperty<FBoolProperty>(MatCfg->GetClass(), TEXT("bUseSelfCollisionSpheres")))
				{
					Report.bReflectedChaosConfig = true;
					bAssetReflectedChaosConfig = true;
					if (SelfSphereP->GetPropertyValue_InContainer(MatCfg)) bAssetUseSelfCollisions = true;
				}
				if (const FBoolProperty* SelfInterP = FindFProperty<FBoolProperty>(MatCfg->GetClass(), TEXT("bUseSelfIntersections")))
				{
					if (SelfInterP->GetPropertyValue_InContainer(MatCfg)) Report.bReflectedUseSelfIntersections = true;
				}
				if (const FBoolProperty* CcdP = FindFProperty<FBoolProperty>(MatCfg->GetClass(), TEXT("bUseCCD")))
				{
					if (CcdP->GetPropertyValue_InContainer(MatCfg)) Report.bReflectedUseCCD = true;
				}
			}
			const UClothConfigBase* SolverCfg = SharedChaosCfg ? SharedChaosCfg : MatCfg;
			if (SolverCfg)
			{
				if (const FIntProperty* IterP = FindFProperty<FIntProperty>(SolverCfg->GetClass(), TEXT("IterationCount")))
				{
					Report.ReflectedSolverIterationCount = FMath::Max(Report.ReflectedSolverIterationCount, IterP->GetPropertyValue_InContainer(SolverCfg));
				}
				if (const FIntProperty* MaxIterP = FindFProperty<FIntProperty>(SolverCfg->GetClass(), TEXT("MaxIterationCount")))
				{
					Report.ReflectedSolverMaxIterationCount = FMath::Max(Report.ReflectedSolverMaxIterationCount, MaxIterP->GetPropertyValue_InContainer(SolverCfg));
				}
				if (const FIntProperty* SubdivP = FindFProperty<FIntProperty>(SolverCfg->GetClass(), TEXT("SubdivisionCount")))
				{
					Report.ReflectedSolverSubdivisionCount = FMath::Max(Report.ReflectedSolverSubdivisionCount, SubdivP->GetPropertyValue_InContainer(SolverCfg));
				}
			}

			// Extract MaxDistance, BackstopDistance, BackstopRadius, AnimDriveStiffness, and Chaos stiffness weight maps
			const FPointWeightMap* MaxDistMap = PhysMesh.FindWeightMap(EWeightMapTargetCommon::MaxDistance);
			const FPointWeightMap* BackstopDistMap = PhysMesh.FindWeightMap(EWeightMapTargetCommon::BackstopDistance);
			const FPointWeightMap* BackstopRadMap = PhysMesh.FindWeightMap(EWeightMapTargetCommon::BackstopRadius);
			const FPointWeightMap* AnimDriveMap = PhysMesh.FindWeightMap(EWeightMapTargetCommon::AnimDriveStiffness);
			const FPointWeightMap* TetherStiffMap = PhysMesh.FindWeightMap(ResolveChaosWeightMapTargetId(TEXT("TetherStiffness"), 0));
			const FPointWeightMap* EdgeStiffMap = PhysMesh.FindWeightMap(ResolveChaosWeightMapTargetId(TEXT("EdgeStiffness"), 4));
			const FPointWeightMap* AreaStiffMap = PhysMesh.FindWeightMap(ResolveChaosWeightMapTargetId(TEXT("AreaStiffness"), 6));

			// Audit UE 5.9 FPBDStiffness (1000^x - 1)/999 effective exponential stiffness across active dynamic particles
			auto AuditExponentialStiffnessRange = [&](
				const TCHAR* ConstraintLabel,
				float RawLo,
				float RawHi,
				const FPointWeightMap* OptMap,
				bool bIsStructuralSpring,
				float& InOutReportMinOrMax,
				bool bTrackMax)
			{
				if (RawLo < 0.0f) return;
				const bool bHasActiveMap = (OptMap != nullptr && OptMap->Num() == NumSimV && !OptMap->IsZeroed());
				float EvalMinRaw = RawLo;
				float EvalMaxRaw = RawLo;
				if (bHasActiveMap && RawHi >= 0.0f)
				{
					EvalMinRaw = FLT_MAX;
					EvalMaxRaw = -FLT_MAX;
					bool bAnyDyn = false;
					for (int32 sv = 0; sv < NumSimV; ++sv)
					{
						const float MDv = (MaxDistMap && MaxDistMap->Num() == NumSimV && FMath::IsFinite((*MaxDistMap)[sv])) ? (*MaxDistMap)[sv] : 0.0f;
						if (MDv < FClothTetherData::KinematicDistanceThreshold) continue;
						const float MW = FMath::Clamp((*OptMap)[sv], 0.0f, 1.0f);
						const float RawV = FMath::Lerp(RawLo, RawHi, MW);
						EvalMinRaw = FMath::Min(EvalMinRaw, RawV);
						EvalMaxRaw = FMath::Max(EvalMaxRaw, RawV);
						bAnyDyn = true;
					}
					if (!bAnyDyn)
					{
						EvalMinRaw = FMath::Min(RawLo, RawHi);
						EvalMaxRaw = FMath::Max(RawLo, RawHi);
					}
				}
				const float EffMin = CalcChaosExponentialStiffness(EvalMinRaw);
				const float EffMax = CalcChaosExponentialStiffness(EvalMaxRaw);
				if (bTrackMax)
				{
					InOutReportMinOrMax = FMath::Max(InOutReportMinOrMax, EffMax);
				}
				else
				{
					InOutReportMinOrMax = (InOutReportMinOrMax < 0.0f) ? EffMin : FMath::Min(InOutReportMinOrMax, EffMin);
				}
				// Structural springs (Edge/Area) set in (0.01, 0.35) collapse below 1.03% stiffness (14x triangle stretch / waist accordion);
				// AnimDrive springs intentionally enabled (EvalMaxRaw >= 0.04) but capped < 0.35 collapse below 1% and become inert!
				const float CheckRaw = bIsStructuralSpring ? EvalMinRaw : EvalMaxRaw;
				const float CheckEff = bIsStructuralSpring ? EffMin : EffMax;
				const float ActiveFloor = bIsStructuralSpring ? 0.01f : 0.04f;
				if (CheckRaw >= ActiveFloor && CheckRaw < 0.35f)
				{
					++Report.ExpStiffnessDeadZoneConstraintCount;
					FClothSolverOffender Off;
					Off.AssetOrSectionName = Asset->GetName();
					Off.IssueType = TEXT("EXP_STIFFNESS_DEAD_ZONE");
					Off.BoneName = ConstraintLabel;
					Off.SeverityValue = (1.0f - CheckEff) * 100.0f;
					Off.Detail = FString::Printf(
						TEXT("%s sets %s raw=%.3f (Low=%.3f, High=%.3f, map=%d), which UE 5.9 FPBDStiffness (1000^x-1)/999 crushes to %.3f%% effective stiffness (< 1.03%% rubber/dead zone; use >= 0.65)!"),
						*Asset->GetName(), ConstraintLabel, CheckRaw, RawLo, RawHi, bHasActiveMap ? 1 : 0, CheckEff * 100.0f);
					Offenders.Add(MoveTemp(Off));
				}
			};
			AuditExponentialStiffnessRange(TEXT("EdgeStiffness"), EdgeStiffLo, EdgeStiffHi, EdgeStiffMap, /*bIsStructuralSpring=*/true, Report.ReflectedEffectiveEdgeStiffnessMin, /*bTrackMax=*/false);
			AuditExponentialStiffnessRange(TEXT("AreaStiffness"), AreaStiffLo, AreaStiffHi, AreaStiffMap, /*bIsStructuralSpring=*/true, Report.ReflectedEffectiveAreaStiffnessMin, /*bTrackMax=*/false);
			if (TetherStiffLo >= 0.0f)
			{
				const bool bHasTethMap = (TetherStiffMap != nullptr && TetherStiffMap->Num() == NumSimV && !TetherStiffMap->IsZeroed());
				const float MinTethRaw = (bHasTethMap && TetherStiffHi >= 0.0f) ? FMath::Min(TetherStiffLo, TetherStiffHi) : TetherStiffLo;
				const float EffTeth = CalcChaosExponentialStiffness(MinTethRaw);
				Report.ReflectedEffectiveTetherStiffnessMin = (Report.ReflectedEffectiveTetherStiffnessMin < 0.0f)
					? EffTeth
					: FMath::Min(Report.ReflectedEffectiveTetherStiffnessMin, EffTeth);
			}
			AuditExponentialStiffnessRange(TEXT("AnimDriveStiffness"), AnimDriveConfigLo, AnimDriveConfigHi, AnimDriveMap, /*bIsStructuralSpring=*/false, Report.ReflectedEffectiveAnimDriveStiffnessMax, /*bTrackMax=*/true);

			TArray<float> MaxDist;
			MaxDist.Init(0.0f, NumSimV);
			TArray<bool> IsKinematic;
			IsKinematic.Init(true, NumSimV);
			TArray<FName> DomBoneNames;
			DomBoneNames.Init(NAME_None, NumSimV);
			TArray<EAnatRegion> VertRegions;
			VertRegions.Init(EAnatRegion::Unknown, NumSimV);

			int32 AssetDynamicTissueVerts = 0;
			int32 AssetZeroSlackVerts = 0;
			int32 AssetSwayContamVerts = 0;
			float AssetMaxContamW = 0.0f;
			float AssetMaxInducedSwayMm = 0.0f;
			FName AssetWorstContamBone = NAME_None;
			FVector AssetWorstContamLoc = FVector::ZeroVector;

			for (int32 v = 0; v < NumSimV; ++v)
			{
				const float MD = (MaxDistMap && MaxDistMap->Num() == NumSimV && FMath::IsFinite((*MaxDistMap)[v])) ? (*MaxDistMap)[v] : 0.0f;
				MaxDist[v] = MD;
				// Authoritative UE 5.9 threshold: FClothTetherData::KinematicDistanceThreshold (0.1f cm)
				const bool bKin = (MD < FClothTetherData::KinematicDistanceThreshold);
				IsKinematic[v] = bKin;
				if (bKin) ++Report.KinematicVertexCount;
				else ++Report.DynamicVertexCount;
				++Report.SimVertexCount;

				float ParticleEffAnimDrive = 0.0f;
				if (AnimDriveMap && AnimDriveMap->Num() == NumSimV && FMath::IsFinite((*AnimDriveMap)[v]))
				{
					const float ADW = FMath::Clamp((*AnimDriveMap)[v], 0.0f, 1.0f);
					ParticleEffAnimDrive = (AnimDriveConfigLo >= 0.0f && AnimDriveConfigHi >= 0.0f)
						? FMath::Lerp(AnimDriveConfigLo, AnimDriveConfigHi, ADW)
						: ADW;
				}
				else if (AnimDriveConfigLo > 0.0f)
				{
					ParticleEffAnimDrive = AnimDriveConfigLo;
				}

				// Resolve dominant bone from FClothVertBoneData -> UsedBoneNames AND audit soft-body/RBF sway contamination
				if (PhysMesh.BoneData.IsValidIndex(v))
				{
					const FClothVertBoneData& BD = PhysMesh.BoneData[v];
					const int32 NInf = FMath::Clamp(BD.NumInfluences, 0, static_cast<int32>(FClothVertBoneData::MaxTotalInfluences));
					float BestW = -1.0f;
					int32 BestUsedIdx = INDEX_NONE;
					for (int32 k = 0; k < NInf; ++k)
					{
						if (BD.BoneWeights[k] > BestW && Asset->UsedBoneNames.IsValidIndex(BD.BoneIndices[k]))
						{
							BestW = BD.BoneWeights[k];
							BestUsedIdx = BD.BoneIndices[k];
						}
					}
					if (BestUsedIdx != INDEX_NONE)
					{
						DomBoneNames[v] = Asset->UsedBoneNames[BestUsedIdx];
						VertRegions[v] = ClassifyBoneRegion(DomBoneNames[v]);
					}

					// Dynamic torso/chest/pelvis cloth particles retain AnimationPositions & AnimationVelocities via PhysMesh.BoneData
					// (driving both FPBDAnimDriveConstraint targets and MaxDistance sphere centers). Soft-body auxiliary bones (pp_*, breast, glute)
					// or pectoral RBF helpers (clavicle_pec_*) on AnimDrive-active particles force the bodice target itself to sway laterally!
					if (!bKin && VertRegions[v] == EAnatRegion::TorsoPelvisSkirt)
					{
						float SoftBodyW = 0.0f;
						float PecRbfW = 0.0f;
						FName LocalWorstContam = NAME_None;
						float LocalWorstW = 0.0f;
						for (int32 k = 0; k < NInf; ++k)
						{
							const float W = BD.BoneWeights[k];
							if (!FMath::IsFinite(W) || W < 0.04f || !Asset->UsedBoneNames.IsValidIndex(BD.BoneIndices[k])) continue;
							const FName BName = Asset->UsedBoneNames[BD.BoneIndices[k]];
							if (IsSoftBodyFleshAuxiliaryBone(BName))
							{
								SoftBodyW += W;
								if (W > LocalWorstW) { LocalWorstW = W; LocalWorstContam = BName; }
							}
							else if (ParticleEffAnimDrive >= 0.15f && IsPectoralOrCorrectiveRbfBone(BName))
							{
								PecRbfW += W;
								if (W > LocalWorstW) { LocalWorstW = W; LocalWorstContam = BName; }
							}
						}
						const float TotalContamW = SoftBodyW + PecRbfW;
						if (SoftBodyW >= 0.10f || PecRbfW >= 0.15f)
						{
							++AssetSwayContamVerts;
							if (TotalContamW > AssetMaxContamW)
							{
								AssetMaxContamW = TotalContamW;
								AssetWorstContamBone = LocalWorstContam;
								AssetWorstContamLoc = FVector(PhysMesh.Vertices[v]);
							}
							if (bPoseDiffersFromRef && RefToEvalMats.Num() == NumBones && !PhysMesh.Vertices[v].ContainsNaN())
							{
								const FVector3f RestPv = PhysMesh.Vertices[v];
								FVector3f FullAnimP = FVector3f::ZeroVector;
								FVector3f StructAnimP = FVector3f::ZeroVector;
								float FullWSum = 0.0f, StructWSum = 0.0f;
								for (int32 k = 0; k < NInf; ++k)
								{
									const float W = BD.BoneWeights[k];
									if (!FMath::IsFinite(W) || W <= 1.0e-5f) continue;
									const int32 UsedIdx = static_cast<int32>(BD.BoneIndices[k]);
									if (!Asset->UsedBoneNames.IsValidIndex(UsedIdx)) continue;
									const FName BName = Asset->UsedBoneNames[UsedIdx];
									int32 SkelIdx = Asset->UsedBoneIndices.IsValidIndex(UsedIdx) ? Asset->UsedBoneIndices[UsedIdx] : RefSkel.FindBoneIndex(BName);
									if (!RefToEvalMats.IsValidIndex(SkelIdx)) SkelIdx = RefSkel.FindBoneIndex(BName);
									if (!RefToEvalMats.IsValidIndex(SkelIdx)) continue;
									FullAnimP += RefToEvalMats[SkelIdx].TransformPosition(RestPv) * W;
									FullWSum += W;

									int32 StructIdx = SkelIdx;
									while (StructIdx != INDEX_NONE &&
										(IsSoftBodyFleshAuxiliaryBone(RefSkel.GetBoneName(StructIdx)) || IsPectoralOrCorrectiveRbfBone(RefSkel.GetBoneName(StructIdx))))
									{
										StructIdx = RefSkel.GetParentIndex(StructIdx);
									}
									if (RefToEvalMats.IsValidIndex(StructIdx))
									{
										StructAnimP += RefToEvalMats[StructIdx].TransformPosition(RestPv) * W;
										StructWSum += W;
									}
								}
								if (FullWSum > 1.0e-4f && StructWSum > 1.0e-4f)
								{
									const FVector DiffCm = FVector((FullAnimP / FullWSum) - (StructAnimP / StructWSum));
									const float LatDriftMm = static_cast<float>(FMath::Abs(FVector::DotProduct(DiffCm, CharLeft)) * 10.0);
									const float TotDriftMm = static_cast<float>(DiffCm.Size() * 10.0);
									AssetMaxInducedSwayMm = FMath::Max(AssetMaxInducedSwayMm, FMath::Max(LatDriftMm, TotDriftMm * 0.75f));
								}
							}
						}
					}
				}

				const FVector3f& Pv = PhysMesh.Vertices[v];
				if (!Pv.ContainsNaN() && Pv.GetAbsMax() < 1.0e5f)
				{
					CombinedBounds += FVector(Pv);
					PinTetherDots.Add({ FVector(Pv), bKin ? FColor(65, 145, 255, 220) : FColor(70, 225, 130, 185), 1 });
				}

				// Check Zero-Slack / Over-Glued constraints on dynamic tissue regions
				if (!bKin && IsDynamicTissueBone(DomBoneNames[v]))
				{
					++AssetDynamicTissueVerts;
					bool bLocked = false;
					if (AnimDriveMap && AnimDriveMap->Num() == NumSimV)
					{
						const float ADWeight = (*AnimDriveMap)[v];
						// Honor UE 5.9 FChaosClothWeightedValue reversed ranges (Low > High; ChaosClothConfig.h:19)
						const float EffAD = (AnimDriveConfigLo >= 0.0f && AnimDriveConfigHi >= 0.0f)
							? FMath::Lerp(AnimDriveConfigLo, AnimDriveConfigHi, FMath::Clamp(ADWeight, 0.0f, 1.0f))
							: ADWeight;
						if (FMath::IsFinite(EffAD) && EffAD >= 0.85f) bLocked = true;
					}
					else if (AnimDriveConfigLo >= 0.85f)
					{
						bLocked = true;
					}
					if (BackstopRadMap && BackstopDistMap && BackstopRadMap->Num() == NumSimV && BackstopDistMap->Num() == NumSimV)
					{
						const float BR = (*BackstopRadMap)[v];
						const float BDv = (*BackstopDistMap)[v];
						if (FMath::IsFinite(BR) && FMath::IsFinite(BDv) && BR > 0.5f && BDv <= 0.05f && MD < 1.0f)
						{
							bLocked = true;
						}
					}
					if (bLocked) ++AssetZeroSlackVerts;
				}
			}

			// Config-level zero-slack over dynamic tissue (high friction, or taut TetherScale <= 1.005 with high stiffness
			// AND active bUseBendingElements FlatnessRatio >= 0.85; ChaosClothConfig.h:142,169).
			if (AssetDynamicTissueVerts >= 10)
			{
				const bool bHighFriction = (Friction >= SafeMaxFriction);
				const bool bZeroSlackTethers = (bUseBendingElements && TetherStiffLo >= 0.50f && TetherScaleLo > 0.0f && TetherScaleLo <= 1.005f && FlatnessLo >= 0.85f);
				if (bHighFriction || bZeroSlackTethers)
				{
					bFlaggedZeroSlackConfig = true;
					AssetZeroSlackVerts = FMath::Max(AssetZeroSlackVerts, AssetDynamicTissueVerts);
					FClothSolverOffender Off;
					Off.AssetOrSectionName = Asset->GetName();
					Off.IssueType = TEXT("ZERO_SLACK_TISSUE");
					Off.BoneName = TEXT("DynamicTissue");
					Off.SeverityValue = bHighFriction ? Friction : TetherScaleLo;
					Off.Detail = FString::Printf(TEXT("%s has %s over %d dynamic tissue verts (Friction=%.2f, TetherScaleLo=%.3f, TetherStiffLo=%.2f, FlatnessLo=%.2f)."),
						*Asset->GetName(),
						bHighFriction ? TEXT("excessive cloth-collider Friction") : TEXT("zero-slack taut tethers + high flatness"),
						AssetDynamicTissueVerts, Friction, TetherScaleLo, TetherStiffLo, FlatnessLo);
					Offenders.Add(MoveTemp(Off));
				}
				else if (static_cast<float>(AssetZeroSlackVerts) / static_cast<float>(AssetDynamicTissueVerts) >= 0.25f)
				{
					bFlaggedZeroSlackConfig = true;
					FClothSolverOffender Off;
					Off.AssetOrSectionName = Asset->GetName();
					Off.IssueType = TEXT("ZERO_SLACK_TISSUE");
					Off.BoneName = TEXT("DynamicTissue");
					Off.SeverityValue = static_cast<float>(AssetZeroSlackVerts);
					Off.Detail = FString::Printf(TEXT("%s pins/glues %d/%d dynamic tissue vertices via high AnimDriveStiffness (>=0.85) or zero-clearance Backstop."),
						*Asset->GetName(), AssetZeroSlackVerts, AssetDynamicTissueVerts);
					Offenders.Add(MoveTemp(Off));
				}
			}
			Report.ZeroSlackDynamicTissueVertCount += AssetZeroSlackVerts;
			Report.SwayContaminatedBoneWeightVertCount += AssetSwayContamVerts;
			if (AssetMaxContamW > Report.MaxSwayContaminantBoneWeight)
			{
				Report.MaxSwayContaminantBoneWeight = AssetMaxContamW;
				Report.WorstSwayContaminantBoneName = AssetWorstContamBone.ToString();
			}
			Report.InducedAnimDriveSwayMm = FMath::Max(Report.InducedAnimDriveSwayMm, AssetMaxInducedSwayMm);
			if (AssetSwayContamVerts >= 4)
			{
				FClothSolverOffender Off;
				Off.AssetOrSectionName = Asset->GetName();
				Off.IssueType = TEXT("ANIM_DRIVE_BONE_SWAY_CONTAMINATION");
				Off.BoneName = AssetWorstContamBone.ToString();
				Off.SeverityValue = (AssetMaxInducedSwayMm > 0.5f) ? AssetMaxInducedSwayMm : (AssetMaxContamW * 100.0f);
				Off.LocationCm = AssetWorstContamLoc;
				Off.Detail = FString::Printf(
					TEXT("%s retains soft-body / pectoral-RBF bone weights (%s, maxW=%.2f, inducedSway=%.1f mm) on %d dynamic torso/chest PhysicalMeshData.BoneData particles (fold onto structural spine/pelvis parent!)."),
					*Asset->GetName(), *Off.BoneName, AssetMaxContamW, AssetMaxInducedSwayMm, AssetSwayContamVerts);
				Offenders.Add(MoveTemp(Off));
			}

			// 1A. Audit compiled Geodesic / Euclidean tether anchor graph (UE 5.9 ClothTetherData.cpp:657: <0>=Anchor, <1>=Dynamic, <2>=RefLen)
			const FClothTetherData& ActiveTethers = (bUseGeodesic && PhysMesh.GeodesicTethers.Tethers.Num() > 0)
				? PhysMesh.GeodesicTethers
				: (PhysMesh.EuclideanTethers.Tethers.Num() > 0 ? PhysMesh.EuclideanTethers : PhysMesh.GeodesicTethers);

			TSet<int32> AuditedTorsoDynamicNodes;
			TSet<int32> LimbAnchoredDynamicNodes;
			TMap<FName, int32> AssetLimbAnchorBoneCounts;
			int32 DrawnBadTethers = 0;

			for (const TArray<TTuple<int32, int32, float>>& Batch : ActiveTethers.Tethers)
			{
				for (const TTuple<int32, int32, float>& T : Batch)
				{
					const int32 AnchorIdx = T.Get<0>();
					const int32 DynIdx = T.Get<1>();
					if (AnchorIdx < 0 || AnchorIdx >= NumSimV || DynIdx < 0 || DynIdx >= NumSimV) continue;

					// Focus on torso/pelvis/skirt/thigh dynamic particles (sleeves anchoring to arms is normal!)
					const EAnatRegion DynReg = VertRegions[DynIdx];
					if (DynReg != EAnatRegion::TorsoPelvisSkirt && DynReg != EAnatRegion::Thigh) continue;
					AuditedTorsoDynamicNodes.Add(DynIdx);

					const EAnatRegion AnchorReg = VertRegions[AnchorIdx];
					if (AnchorReg == EAnatRegion::ArmOrHand || AnchorReg == EAnatRegion::LowerLegOrFoot)
					{
						LimbAnchoredDynamicNodes.Add(DynIdx);
						++AssetLimbAnchorBoneCounts.FindOrAdd(DomBoneNames[AnchorIdx]);
						++GlobalLimbAnchorBoneCounts.FindOrAdd(DomBoneNames[AnchorIdx]);
						if (DrawnBadTethers < 160 &&
							!PhysMesh.Vertices[AnchorIdx].ContainsNaN() &&
							!PhysMesh.Vertices[DynIdx].ContainsNaN())
						{
							TetherLines.Add({ FVector(PhysMesh.Vertices[AnchorIdx]), FVector(PhysMesh.Vertices[DynIdx]), FColor(255, 40, 180, 255) });
							++DrawnBadTethers;
						}
					}
				}
			}

			Report.AuditedTorsoSkirtTetherCount += AuditedTorsoDynamicNodes.Num();
			Report.LimbAnchoredTetherCount += LimbAnchoredDynamicNodes.Num();
			if (LimbAnchoredDynamicNodes.Num() > 0 && AuditedTorsoDynamicNodes.Num() > 0)
			{
				const float Ratio = static_cast<float>(LimbAnchoredDynamicNodes.Num()) / static_cast<float>(AuditedTorsoDynamicNodes.Num());
				if (Ratio > SafeMaxLimbTetherRatio)
				{
					bAnyAssetFailedLimbTether = true;
					FClothSolverOffender Off;
					Off.AssetOrSectionName = Asset->GetName();
					Off.IssueType = TEXT("LIMB_TETHER");
					FName WorstB = NAME_None;
					int32 BestC = 0;
					for (const auto& KV : AssetLimbAnchorBoneCounts)
					{
						if (KV.Value > BestC) { BestC = KV.Value; WorstB = KV.Key; }
					}
					Off.BoneName = WorstB.ToString();
					Off.SeverityValue = Ratio * 100.0f;
					Off.Detail = FString::Printf(TEXT("%.1f%% (%d/%d) torso/skirt dynamic cloth vertices in %s are tethered to limb bone %s (set TetherEndsMask to shoulder/collar ring!)."),
						Ratio * 100.0f, LimbAnchoredDynamicNodes.Num(), AuditedTorsoDynamicNodes.Num(), *Asset->GetName(), *Off.BoneName);
					Offenders.Add(MoveTemp(Off));
				}
			}

			// 1B. Audit double-wall kinematic/dynamic pin desync + identify inner-wall verts for self-fold filtering
			//     using connected smooth-shell Gauss divergence flux (multi-tube pants/sleeves safe!).
			TArray<FVector3f> SimNorms;
			TArray<bool> AssetInnerFlag;
			TArray<int32> PairedOuterVert;
			ComputeSimPhysMeshNormalsAndInnerFlags(PhysMesh, FVector3f(CharUp), SimNorms, AssetInnerFlag, &PairedOuterVert);

			int32 AssetPairedCount = 0;
			int32 AssetDesyncCount = 0;
			for (int32 v = 0; v < NumSimV; ++v)
			{
				const int32 BestOuter = PairedOuterVert[v];
				if (BestOuter != INDEX_NONE)
				{
					++AssetPairedCount;
					if (IsKinematic[v] != IsKinematic[BestOuter])
					{
						++AssetDesyncCount;
						PinTetherDots.Add({ FVector(PhysMesh.Vertices[v]), FColor(255, 50, 50, 255), 2 });
					}
				}
			}
			Report.PairedDoubleWallVertCount += AssetPairedCount;
			Report.DoubleWallPinDesyncCount += AssetDesyncCount;
			if (AssetPairedCount >= 16)
			{
				const float DesyncR = static_cast<float>(AssetDesyncCount) / static_cast<float>(AssetPairedCount);
				if (DesyncR > SafeMaxDesyncRatio)
				{
					bAnyAssetFailedPinDesync = true;
					FClothSolverOffender Off;
					Off.AssetOrSectionName = Asset->GetName();
					Off.IssueType = TEXT("DOUBLE_WALL_PIN_DESYNC");
					Off.SeverityValue = DesyncR * 100.0f;
					Off.Detail = FString::Printf(TEXT("%.1f%% (%d/%d) double-wall cloth vertex pairs in %s have mismatched kinematic/dynamic MaxDistance pins."),
						DesyncR * 100.0f, AssetDesyncCount, AssetPairedCount, *Asset->GetName());
					Offenders.Add(MoveTemp(Off));
				}
			}

			// 1C. Assemble live simulated positions for this clothing asset (in exact Component Space!)
			const int32 BaseOutV = CombinedRestPos.Num();
			RawAssetToCombinedRange.Add(RawAssetIdx, FCombinedAssetRange{ BaseOutV, NumSimV, ClothLodIdx });
			CombinedRestPos.Reserve(BaseOutV + NumSimV);
			CombinedLivePos.Reserve(BaseOutV + NumSimV);
			CombinedNormals.Reserve(BaseOutV + NumSimV);
			CombinedIsDynamic.Reserve(BaseOutV + NumSimV);
			CombinedIsInnerWall.Reserve(BaseOutV + NumSimV);

			const FClothSimulData* LiveSim = LiveSimDataCopy.Find(RawAssetIdx);
			// UE 5.9 ChaosClothingSimulation.cpp:837 stores Owner SkeletalMesh LODIndex in FClothSimulData::LODIndex;
			// map it through Asset->LodMap[OwnerLod] to verify match against ClothLodIdx!
			bool bLiveSimLodMatches = true;
			if (LiveSim && LiveSim->LODIndex != INDEX_NONE)
			{
				const int32 MappedClothLod = Asset->LodMap.IsValidIndex(LiveSim->LODIndex)
					? Asset->LodMap[LiveSim->LODIndex]
					: LiveSim->LODIndex;
				bLiveSimLodMatches = (MappedClothLod == ClothLodIdx);
			}
			const bool bUseLiveSimVerts = (LiveSim && LiveSim->Positions.Num() == NumSimV && bLiveSimLodMatches);
			if (bUseLiveSimVerts) bConsumedAnyLiveSim = true;
			const bool bSkinSimToEvalPose = (!bUseLiveSimVerts && bPoseDiffersFromRef && RefToEvalMats.Num() == NumBones && PhysMesh.BoneData.Num() == NumSimV);
			for (int32 v = 0; v < NumSimV; ++v)
			{
				const FVector3f RestP = PhysMesh.Vertices[v];
				FVector3f LiveP = RestP;
				FVector3f LiveN = SimNorms[v];
				if (bUseLiveSimVerts && !LiveSim->Positions[v].ContainsNaN())
				{
					// UE 5.9 ChaosClothingSimulation.cpp:787-821: ComponentRelativeTransform maps ReferenceBoneSpace -> Component Space!
					const FVector CompP = LiveSim->ComponentRelativeTransform.TransformPosition(FVector(LiveSim->Positions[v]));
					if (!CompP.ContainsNaN()) LiveP = FVector3f(CompP);
				}
				else if (bSkinSimToEvalPose && !RestP.ContainsNaN())
				{
					// Match UE 5.9 ChaosClothingSimulationAccessoryMesh.cpp:153-180 LBS skinning via FClothVertBoneData + UsedBoneIndices
					const FClothVertBoneData& BD = PhysMesh.BoneData[v];
					const int32 InfCount = FMath::Clamp(BD.NumInfluences, 0, static_cast<int32>(FClothVertBoneData::MaxTotalInfluences));
					FVector3f AccP = FVector3f::ZeroVector;
					FVector3f AccN = FVector3f::ZeroVector;
					float SumW = 0.0f;
					for (int32 k = 0; k < InfCount; ++k)
					{
						const float W = BD.BoneWeights[k];
						if (!FMath::IsFinite(W) || W <= 0.0f) continue;
						const int32 UsedIdx = static_cast<int32>(BD.BoneIndices[k]);
						int32 SkelBoneIdx = INDEX_NONE;
						if (Asset->UsedBoneIndices.IsValidIndex(UsedIdx) && RefToEvalMats.IsValidIndex(Asset->UsedBoneIndices[UsedIdx]))
						{
							SkelBoneIdx = Asset->UsedBoneIndices[UsedIdx];
						}
						else if (Asset->UsedBoneNames.IsValidIndex(UsedIdx))
						{
							SkelBoneIdx = RefSkel.FindBoneIndex(Asset->UsedBoneNames[UsedIdx]);
						}
						if (RefToEvalMats.IsValidIndex(SkelBoneIdx))
						{
							AccP += RefToEvalMats[SkelBoneIdx].TransformPosition(RestP) * W;
							if (!LiveN.IsNearlyZero())
							{
								AccN += RefToEvalMats[SkelBoneIdx].TransformVector(LiveN) * W;
							}
							SumW += W;
						}
					}
					if (SumW > 1.0e-5f)
					{
						const FVector3f PosedP = AccP / SumW;
						if (!PosedP.ContainsNaN()) LiveP = PosedP;
						if (!AccN.ContainsNaN() && AccN.SizeSquared() > 1.0e-6f) LiveN = AccN.GetSafeNormal();
					}
				}
				CombinedRestPos.Add(RestP);
				CombinedLivePos.Add(LiveP);
				CombinedNormals.Add(LiveN);
				CombinedIsDynamic.Add(!IsKinematic[v]);
				CombinedIsInnerWall.Add(AssetInnerFlag[v]);
				CombinedHasSelfCollision.Add(!bAssetReflectedChaosConfig || bAssetUseSelfCollisions);
			}
			if (bAssetReflectedChaosConfig)
			{
				bool bAssetHasAnyDynamic = false;
				for (int32 v = 0; v < NumSimV; ++v) { if (!IsKinematic[v]) { bAssetHasAnyDynamic = true; break; } }
				if (bAssetHasAnyDynamic)
				{
					bSawAnyDynamicReflectedConfig = true;
					if (!bAssetUseSelfCollisions)
					{
						bAllDynamicAssetsUseSelfCollisions = false;
					}
				}
			}
			for (int32 i = 0; i + 2 < PhysMesh.Indices.Num(); i += 3)
			{
				const uint32 i0 = PhysMesh.Indices[i], i1 = PhysMesh.Indices[i + 1], i2 = PhysMesh.Indices[i + 2];
				if (i0 < static_cast<uint32>(NumSimV) && i1 < static_cast<uint32>(NumSimV) && i2 < static_cast<uint32>(NumSimV))
				{
					CombinedIndices.Add(static_cast<uint32>(BaseOutV) + i0);
					CombinedIndices.Add(static_cast<uint32>(BaseOutV) + i1);
					CombinedIndices.Add(static_cast<uint32>(BaseOutV) + i2);
					CombinedTriOwnerAssetLod.Add(FIntPoint(RawAssetIdx, ClothLodIdx));
				}
			}
		}

		if (bIsDataflowChaosCloth && CommonAssets.Num() == 0)
		{
			// UE 5.9 Dataflow UChaosClothComponent / UChaosClothAsset live render/VRAM audit path
			// (zero link dependency on ChaosClothAssetEngine; feeds Check 2/4/5/6 & 4-panel strip).
			FActualGpuMeshReadbackData DataflowLiveRead;
			FTransform DataflowCaptureC2W = FTransform::Identity;
			bool bGotDataflowLive = false;
			if (USkinnedMeshComponent* LiveDFCloth = WeakClothSkinned.Get();
				IsValid(LiveDFCloth) && LiveDFCloth->IsRegistered() && IsValid(LiveDFCloth->GetWorld()))
			{
				// Hoist driver & pose-target audit guards + ON_SCOPE_EXIT restore across BOTH the stepping loop
				// AND the DataflowLiveRead GPU/CPU capture so restoration never wipes the stepped state before readback!
				FScopedChaosClothSimInEditorGuard DFSimGuard(LiveDFCloth);
				TUniquePtr<FScopedSkeletalAuditGuard> DFDrvGuard;
				TUniquePtr<FScopedSkeletalAuditGuard> DFPoseGuard;
				FScopedCompanionFaceSync DFCompanionFaceSync;
				TWeakObjectPtr<USkeletalMeshComponent> WeakDFDrv;
				EAnimationMode::Type PrevDFMode = EAnimationMode::AnimationBlueprint;
				FSingleAnimationPlayData PrevDFData;
				bool bModifiedDFDriver = false;
				ON_SCOPE_EXIT
				{
					if (bModifiedDFDriver)
					{
						if (USkeletalMeshComponent* D = WeakDFDrv.Get(); IsValid(D))
						{
							D->AnimationData = PrevDFData;
							D->SetAnimationMode(PrevDFMode);
							D->RefreshBoneTransforms(nullptr);
							FinalizeBoneTransformsAndRefreshFollowers(D, /*bMarkRenderDirty=*/true);
						}
						if (USkeletalMeshComponent* PT = WeakPrePoseTarget.Get(); IsValid(PT) && PT != WeakDFDrv.Get())
						{
							PT->RefreshBoneTransforms(nullptr);
							FinalizeBoneTransformsAndRefreshFollowers(PT, /*bMarkRenderDirty=*/true);
						}
						DFCompanionFaceSync.SyncPoseFromBody(/*bMarkRenderDirty=*/true);
						if (USkinnedMeshComponent* C = WeakClothSkinned.Get(); IsValid(C))
						{
							ResetClothSimulationAfterPoseRestore(C);
						}
					}
				};

				if (bHasExplicitAnimPose && Config.bStepLiveClothForAnimation && IsValid(OptionalAnimationAsset))
				{
					USkeletalMeshComponent* DFPoseTarget = WeakPrePoseTarget.Get();
					USkeletalMeshComponent* DFDriver = WeakPreExternalDriver.Get();
					if (!IsValid(DFDriver)) DFDriver = DFPoseTarget;
					if (IsValid(DFDriver) && DFDriver->IsRegistered())
					{
						FSkeletalAuditGuardOptions DFDrvOpts;
						DFDrvOpts.bEnableEditorAnimation = true;
						DFDrvOpts.bForceEnableAnimation = true;
						DFDrvGuard = MakeUnique<FScopedSkeletalAuditGuard>(DFDriver, DFDrvOpts);
						if (IsValid(DFPoseTarget) && DFPoseTarget != DFDriver && DFPoseTarget->IsRegistered())
						{
							DFPoseGuard = MakeUnique<FScopedSkeletalAuditGuard>(DFPoseTarget, DFDrvOpts);
						}
						PrevDFMode = DFDriver->GetAnimationMode();
						PrevDFData = DFDriver->AnimationData;
						WeakDFDrv = DFDriver;
						bModifiedDFDriver = true;

						DFDriver->SetAnimationMode(EAnimationMode::AnimationSingleNode);
						if (DFDriver->GetSingleNodeInstance() == nullptr) DFDriver->InitAnim(true);
						DFDriver->SetAnimation(OptionalAnimationAsset);
						DFDriver->Stop();
						const float ClipLen = FMath::Max(OptionalAnimationAsset->GetPlayLength(), 0.05f);
						const float SafeRateScaleDF = GetSafeAnimRateScale(OptionalAnimationAsset);
						const float TargetT = ClipLen * 0.5f;
						const float StepDt = 1.0f / 60.0f;
						const int32 NumSteps = FMath::Clamp(FMath::RoundToInt32((TargetT / SafeRateScaleDF) / StepDt), 4, 60);
						DFCompanionFaceSync.Attach(DFPoseTarget, DFDriver, nullptr, ClothSkinned);
						for (int32 s = 1; s <= NumSteps && WeakDFDrv.IsValid() && WeakClothSkinned.IsValid(); ++s)
						{
							const float TCur = TargetT * (static_cast<float>(s) / static_cast<float>(NumSteps));
							WeakDFDrv->SetPosition(TCur, false);
							WeakDFDrv->TickAnimation(StepDt, false);
							if (!WeakDFDrv.IsValid()) break;
							WeakDFDrv->RefreshBoneTransforms(nullptr);
							if (!WeakDFDrv.IsValid()) break;
							WeakDFDrv->UpdateComponentToWorld();
							FinalizeBoneTransformsAndRefreshFollowers(WeakDFDrv.Get(), /*bMarkRenderDirty=*/false);
							if (WeakPrePoseTarget.IsValid() && WeakPrePoseTarget.Get() != WeakDFDrv.Get())
							{
								WeakPrePoseTarget->TickAnimation(StepDt, false);
								WeakPrePoseTarget->RefreshBoneTransforms(nullptr);
								WeakPrePoseTarget->UpdateComponentToWorld();
								FinalizeBoneTransformsAndRefreshFollowers(WeakPrePoseTarget.Get(), /*bMarkRenderDirty=*/false);
							}
							DFCompanionFaceSync.SyncPoseFromBody(/*bMarkRenderDirty=*/false);
							if (WeakClothSkinned.IsValid())
							{
								StepChaosClothComponentSync(WeakClothSkinned.Get(), StepDt);
							}
						}
						// Capture stepped bone transforms into EvalPoseCS before ON_SCOPE_EXIT restores the driver!
						// Never trust a non-LeaderPose UChaosClothComponent's ComponentSpaceTransforms (UE 5.9 initializes
						// them to static RefPose); always resolve from LeaderPoseComponent / WeakPrePoseTarget into
						// cloth component space via BodyToClothCS with child-bone propagation!
						if (USkinnedMeshComponent* LiveStepCloth = WeakClothSkinned.Get(); IsValid(LiveStepCloth))
						{
							USkeletalMeshComponent* PoseSrcComp = Cast<USkeletalMeshComponent>(LiveStepCloth->LeaderPoseComponent.Get());
							if (!IsValid(PoseSrcComp) || !PoseSrcComp->GetSkeletalMeshAsset())
							{
								PoseSrcComp = WeakPrePoseTarget.Get();
							}
							if (!IsValid(PoseSrcComp) || !PoseSrcComp->GetSkeletalMeshAsset())
							{
								PoseSrcComp = WeakDFDrv.Get();
							}
							if (IsValid(PoseSrcComp) && PoseSrcComp->GetSkeletalMeshAsset())
							{
								USkeletalMesh* SrcMesh = PoseSrcComp->GetSkeletalMeshAsset();
								const FReferenceSkeleton& SrcRefSkel = SrcMesh->GetRefSkeleton();
								TArray<FTransform> SrcRefCS;
								SrcRefCS.SetNum(SrcRefSkel.GetNum());
								const TArray<FTransform>& SrcLocal = SrcRefSkel.GetRefBonePose();
								for (int32 sb = 0; sb < SrcRefSkel.GetNum(); ++sb)
								{
									const int32 SP = SrcRefSkel.GetParentIndex(sb);
									SrcRefCS[sb] = (SP != INDEX_NONE && SP < sb && SrcLocal.IsValidIndex(sb))
										? (SrcLocal[sb] * SrcRefCS[SP])
										: (SrcLocal.IsValidIndex(sb) ? SrcLocal[sb] : FTransform::Identity);
									SrcRefCS[sb].NormalizeRotation();
								}
								TArray<FTransform> SrcLiveCS;
								if (TryGetLivePoseCS(PoseSrcComp, SrcMesh, SrcRefCS, SrcLiveCS))
								{
									const FTransform SrcToClothCS = PoseSrcComp->GetComponentTransform().GetRelativeTransform(LiveStepCloth->GetComponentTransform());
									if (!SrcToClothCS.ContainsNaN())
									{
										const TArray<FTransform>& ClothRefLocal = RefSkel.GetRefBonePose();
										for (int32 cb = 0; cb < RefSkel.GetNum() && cb < EvalPoseCS.Num(); ++cb)
										{
											const int32 SrcIdx = SrcRefSkel.FindBoneIndex(RefSkel.GetBoneName(cb));
											if (SrcLiveCS.IsValidIndex(SrcIdx) && !SrcLiveCS[SrcIdx].ContainsNaN())
											{
												FTransform Mapped = SrcLiveCS[SrcIdx] * SrcToClothCS;
												Mapped.NormalizeRotation();
												if (!Mapped.ContainsNaN())
												{
													EvalPoseCS[cb] = Mapped;
													continue;
												}
											}
											const int32 P = RefSkel.GetParentIndex(cb);
											if (P != INDEX_NONE && P < cb && ClothRefLocal.IsValidIndex(cb))
											{
												EvalPoseCS[cb] = ClothRefLocal[cb] * EvalPoseCS[P];
												EvalPoseCS[cb].NormalizeRotation();
											}
										}
									}
								}
							}
						}
					}
				}
				if (USkinnedMeshComponent* LiveDFCloth2 = WeakClothSkinned.Get(); IsValid(LiveDFCloth2))
				{
					// Snapshot component-to-world transform BEFORE ON_SCOPE_EXIT restores animated sockets/parents
					// (use InverseTransformPosition later so non-uniform scale + rotation stays exact!).
					DataflowCaptureC2W = LiveDFCloth2->GetComponentTransform();
					if (!GUsingNullRHI && GDynamicRHI != nullptr && FApp::CanEverRender())
					{
						FCaptureSession DFSess(LiveDFCloth2->GetWorld(), 256, /*bInEnableHardwareRhi=*/true);
						const FActualGpuMeshReadbackData* BodyG = nullptr;
						const FActualGpuMeshReadbackData* ClothG = nullptr;
						UPrimitiveComponent* BodyPrimForDF = Cast<UPrimitiveComponent>(WeakBodyObj.Get());
						if (!BodyPrimForDF) BodyPrimForDF = WeakPrePoseTarget.Get();
						if (BodyPrimForDF)
						{
							USkinnedMeshComponent* DFFace = FindCompanionFaceSkinnedComponent(BodyPrimForDF);
							if (DispatchAndReadBodyBeforeGarmentGpuGeometry(DFSess, BodyPrimForDF, LiveDFCloth2, DFFace, BodyG, ClothG, nullptr, /*bPrepareSession=*/true) &&
								ClothG && ClothG->WorldPositions.Num() >= 3 && ClothG->Indices.Num() >= 3)
							{
								DataflowLiveRead = *ClothG;
								bGotDataflowLive = true;
							}
						}
						else
						{
							TArray<UPrimitiveComponent*> OneComp = { LiveDFCloth2 };
							DFSess.PrepareFrameForComponents(OneComp);
							if (const FActualGpuMeshReadbackData* ClothGOnly = DFSess.GetOrReadGeometry(LiveDFCloth2);
								ClothGOnly && ClothGOnly->WorldPositions.Num() >= 3 && ClothGOnly->Indices.Num() >= 3)
							{
								DataflowLiveRead = *ClothGOnly;
								bGotDataflowLive = true;
							}
						}
					}
					if (!bGotDataflowLive && WeakClothSkinned.IsValid())
					{
						if (ExtractActualWorldGeometryForPrimitive(WeakClothSkinned.Get(), DataflowLiveRead) &&
							DataflowLiveRead.WorldPositions.Num() >= 3 && DataflowLiveRead.Indices.Num() >= 3)
						{
							bGotDataflowLive = true;
						}
					}
				}
			}

			if (const FSkeletalMeshRenderData* DFRD = ClothSkinnedAsset->GetResourceForRendering(); DFRD && DFRD->LODRenderData.Num() > 0)
			{
				int32 SafeDFLod = FMath::Clamp(Config.ActiveLOD, 0, DFRD->LODRenderData.Num() - 1);
				if (bGotDataflowLive && DataflowLiveRead.bVerticesInRenderOrder && DFRD->LODRenderData.IsValidIndex(DataflowLiveRead.ActiveLOD))
				{
					SafeDFLod = DataflowLiveRead.ActiveLOD;
				}
				Report.EvaluatedLod = SafeDFLod;
				const FSkeletalMeshLODRenderData& DFLodRD = DFRD->LODRenderData[SafeDFLod];
				const FPositionVertexBuffer& DFPosVB = DFLodRD.StaticVertexBuffers.PositionVertexBuffer;
				const FStaticMeshVertexBuffer& DFSMVB = DFLodRD.StaticVertexBuffers.StaticMeshVertexBuffer;
				const uint32 NumDFV = DFPosVB.GetNumVertices();
				const bool bCanReadDFPos = (NumDFV >= 3 && DFPosVB.GetVertexData() != nullptr &&
					(!FPlatformProperties::RequiresCookedData() || DFPosVB.GetAllowCPUAccess()));
				const FRawStaticIndexBuffer16or32Interface* DFIB = IsMultiSizeIndexContainerCPUAccessible(DFLodRD.MultiSizeIndexContainer)
					? DFLodRD.MultiSizeIndexContainer.GetIndexBuffer()
					: nullptr;
				if (bCanReadDFPos && DFIB && DFIB->Num() >= 3)
				{
					const bool bCanReadDFNorm = IsStaticMeshTangentsCPUAccessible(DFSMVB, NumDFV);
					const bool bLiveMatchesCount = (bGotDataflowLive && DataflowLiveRead.bVerticesInRenderOrder && DataflowLiveRead.WorldPositions.Num() == static_cast<int32>(NumDFV));
					CombinedRestPos.Reserve(NumDFV);
					CombinedLivePos.Reserve(NumDFV);
					CombinedNormals.Reserve(NumDFV);
					CombinedIsDynamic.Init(true, NumDFV);
					CombinedIsInnerWall.Init(false, NumDFV);
					CombinedHasSelfCollision.Init(true, NumDFV);
					for (uint32 v = 0; v < NumDFV; ++v)
					{
						const FVector3f RP = DFPosVB.VertexPosition(v);
						FVector3f LP = RP;
						if (bLiveMatchesCount && !DataflowLiveRead.WorldPositions[v].ContainsNaN())
						{
							const FVector LocP = DataflowCaptureC2W.InverseTransformPosition(DataflowLiveRead.WorldPositions[v]);
							if (!LocP.ContainsNaN()) LP = FVector3f(LocP);
						}
						const FVector3f N = bCanReadDFNorm ? FVector3f(DFSMVB.VertexTangentZ(v)).GetSafeNormal() : FVector3f::ZeroVector;
						CombinedRestPos.Add(RP);
						CombinedLivePos.Add(LP);
						CombinedNormals.Add(N);
						if (!LP.ContainsNaN() && LP.GetAbsMax() < 1.0e5f) CombinedBounds += FVector(LP);
					}
					for (const FSkelMeshRenderSection& Sec : DFLodRD.RenderSections)
					{
						if (Sec.bDisabled || Sec.NumTriangles == 0) continue;
						const uint32 StartI = Sec.BaseIndex;
						const uint32 EndI = FMath::Min<uint32>(StartI + Sec.NumTriangles * 3u, static_cast<uint32>(DFIB->Num()));
						for (uint32 i = StartI; i + 2 < EndI; i += 3)
						{
							const uint32 i0 = DFIB->Get(i), i1 = DFIB->Get(i + 1), i2 = DFIB->Get(i + 2);
							if (i0 < NumDFV && i1 < NumDFV && i2 < NumDFV)
							{
								CombinedIndices.Add(i0);
								CombinedIndices.Add(i1);
								CombinedIndices.Add(i2);
								CombinedTriOwnerAssetLod.Add(FIntPoint(0, SafeDFLod));
							}
						}
					}
					Report.AuditedClothingAssetCount = 1;
					Report.DynamicVertexCount = static_cast<int32>(NumDFV);
					bConsumedAnyLiveSim = bLiveMatchesCount;
				}
			}
			if (CombinedLivePos.Num() < 3 || CombinedIndices.Num() < 3)
			{
				return FailClosed(TEXT("CLOTH_SOLVER_NO_CLOTH_DATA"), FString::Printf(TEXT("Failed to read render mesh geometry from Dataflow UChaosClothAsset %s."), *Report.TargetName));
			}
		}

		if (bSawAnyDynamicReflectedConfig)
		{
			Report.bReflectedUseSelfCollisions = bAllDynamicAssetsUseSelfCollisions;
		}
		Report.bReadLiveClothSimData = bConsumedAnyLiveSim;

		// 1D. Hidden-Component Active Cloth Simulation Leak + Raw Unclamped FMeshToMeshVertData (ClothMappingDataLODs) Integrity Audit
		if (USkeletalMeshComponent* LiveClothComp = WeakClothComp.Get(); IsValid(LiveClothComp))
		{
			const AActor* ClothOwner = LiveClothComp->GetOwner();
			// Check runtime/scene visibility only (exclude temporary Editor viewport 'H' IsHiddenEd() toggles during level inspection).
			const bool bOwnerHidden = (ClothOwner != nullptr) && ClothOwner->IsHidden();
			const bool bCompHidden = !LiveClothComp->IsVisible() || LiveClothComp->bHiddenInGame || bOwnerHidden;
			const bool bClothUnsuspended = !LiveClothComp->bDisableClothSimulation && !LiveClothComp->IsClothingSimulationSuspended();
			const bool bTicksWhileHidden = (LiveClothComp->VisibilityBasedAnimTickOption == EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones);
			if (bCompHidden && bClothUnsuspended && bTicksWhileHidden && Report.DynamicVertexCount > 0)
			{
				Report.bHiddenComponentSimulatingLeak = true;
				FClothSolverOffender Off;
				Off.AssetOrSectionName = LiveClothComp->GetName();
				Off.IssueType = TEXT("HIDDEN_CLOTH_SIM_LEAK");
				Off.SeverityValue = static_cast<float>(Report.DynamicVertexCount);
				Off.Detail = FString::Printf(TEXT("Hidden component %s keeps Chaos Cloth active (bDisableClothSimulation=false, AlwaysTickPoseAndRefreshBones) across %d dynamic particles."),
					*LiveClothComp->GetName(), Report.DynamicVertexCount);
				Offenders.Add(MoveTemp(Off));
			}
		}

		// Audit compiled FMeshToMeshVertData (ClothMappingDataLODs) on ClothMesh's active LOD render sections
		if (ClothMesh != nullptr)
		if (const FSkeletalMeshRenderData* MapRD = ClothMesh->GetResourceForRendering())
		{
			const int32 SafeMapLod = FMath::Clamp(Config.ActiveLOD, 0, FMath::Max(0, MapRD->LODRenderData.Num() - 1));
			if (MapRD->LODRenderData.IsValidIndex(SafeMapLod))
			{
				const FSkeletalMeshLODRenderData& MapLodRD = MapRD->LODRenderData[SafeMapLod];
				const FPositionVertexBuffer& RestPosVB = MapLodRD.StaticVertexBuffers.PositionVertexBuffer;
				const FStaticMeshVertexBuffer& RestSMVB = MapLodRD.StaticVertexBuffers.StaticMeshVertexBuffer;
				const uint32 NumRenderV = RestPosVB.GetNumVertices();
				const bool bCanReadRestPos = (NumRenderV > 0 && RestPosVB.GetVertexData() != nullptr &&
					(!FPlatformProperties::RequiresCookedData() || RestPosVB.GetAllowCPUAccess()));
				const bool bCanReadRestNorm = bCanReadRestPos && IsStaticMeshTangentsCPUAccessible(RestSMVB, NumRenderV);
				const FRawStaticIndexBuffer16or32Interface* MapIB = MapLodRD.MultiSizeIndexContainer.IsIndexBufferValid()
					? MapLodRD.MultiSizeIndexContainer.GetIndexBuffer()
					: nullptr;
				const uint32 NumMapIdx = (MapIB && IsMultiSizeIndexContainerCPUAccessible(MapLodRD.MultiSizeIndexContainer))
					? static_cast<uint32>(MapIB->Num())
					: 0u;

				struct FGlobalClothSeamVert
				{
					int32 SecIdx = 0;
					int32 ClothAssetIndex = INDEX_NONE;
					int32 ClothLodIndex = INDEX_NONE;
					FVector3f Pos = FVector3f::ZeroVector;
					bool bHasRestNormal = false;
					FVector3f RestNormal = FVector3f::ZeroVector;
					bool bHasChartInward = false;
					FVector3f ChartInwardDir = FVector3f::ZeroVector;
					float SimBlend = 0.0f;
					bool bHasDriver = false;
					FVector3f DriverPos = FVector3f::ZeroVector;
					double MaxJumpCm = 4.0;
				};
				constexpr float SeamWeldTolCm = 0.045f;
				constexpr float SeamWeldTolSq = SeamWeldTolCm * SeamWeldTolCm;
				TMap<FIntVector, TArray<FGlobalClothSeamVert>> GlobalSeamGrid;

				int32 TotalClothSectionRenderVerts = 0;
				for (int32 SecIdx = 0; SecIdx < MapLodRD.RenderSections.Num(); ++SecIdx)
				{
					const FSkelMeshRenderSection& Sec = MapLodRD.RenderSections[SecIdx];
					if (Sec.bDisabled || !Sec.HasClothingData() || Sec.NumVertices == 0) continue;
					TotalClothSectionRenderVerts += static_cast<int32>(Sec.NumVertices);
					if (Sec.ClothMappingDataLODs.Num() == 0) continue;

					const TArray<FMeshToMeshVertData>& Mapping = Sec.ClothMappingDataLODs[0];
					const uint32 NumEntries = static_cast<uint32>(Mapping.Num());
					if (NumEntries < Sec.NumVertices || (NumEntries % Sec.NumVertices) != 0) continue;
					const uint32 NumInf = NumEntries / Sec.NumVertices;

					const int32 RawSecAssetIdx = static_cast<int32>(Sec.CorrespondClothAssetIndex);
					const UClothingAssetCommon* SecCommon = (MeshClothes.IsValidIndex(RawSecAssetIdx))
						? Cast<UClothingAssetCommon>(MeshClothes[RawSecAssetIdx].Get())
						: nullptr;
					const int32 SecClothLod = Sec.ClothingData.AssetLodIndex;
					const FClothPhysicalMeshData* SecPhys = (SecCommon && SecCommon->LodData.IsValidIndex(SecClothLod))
						? &SecCommon->LodData[SecClothLod].PhysicalMeshData
						: nullptr;
					const int32 NumSecSimV = SecPhys ? SecPhys->Vertices.Num() : 0;

					double SimSpanCm = 100.0;
					double MedianSimEdgeCm = 1.5;
					if (SecPhys && NumSecSimV >= 3)
					{
						FBox SBox(ForceInit);
						for (const FVector3f& SV : SecPhys->Vertices)
						{
							if (!SV.ContainsNaN() && SV.GetAbsMax() < 1.0e5f) SBox += FVector(SV);
						}
						if (SBox.IsValid) SimSpanCm = FMath::Max(SBox.GetSize().GetMax(), 10.0);
						TArray<float> SampleEdges;
						const int32 TriStep = FMath::Max(1, (SecPhys->Indices.Num() / 3) / 256);
						for (int32 ti = 0; ti + 2 < SecPhys->Indices.Num(); ti += 3 * TriStep)
						{
							const uint32 a = SecPhys->Indices[ti], b = SecPhys->Indices[ti + 1];
							if (a < static_cast<uint32>(NumSecSimV) && b < static_cast<uint32>(NumSecSimV))
							{
								const float EL = FVector3f::Dist(SecPhys->Vertices[a], SecPhys->Vertices[b]);
								if (FMath::IsFinite(EL) && EL > 1.0e-4f) SampleEdges.Add(EL);
							}
						}
						if (SampleEdges.Num() > 0)
						{
							SampleEdges.Sort();
							MedianSimEdgeCm = FMath::Max(static_cast<double>(SampleEdges[SampleEdges.Num() / 2]), 0.2);
						}
					}
					const float MaxAllowedNormalOffsetCm = static_cast<float>(FMath::Max(8.0, 0.15 * SimSpanCm));
					const float MaxAllowedRestDriftMm = 15.0f;

					TArray<float> LocalSimBlend;
					LocalSimBlend.Init(0.0f, Sec.NumVertices);
					TArray<bool> LocalHasDriverPos;
					LocalHasDriverPos.Init(false, Sec.NumVertices);
					TArray<FVector3f> LocalDriverPos;
					LocalDriverPos.Init(FVector3f::ZeroVector, Sec.NumVertices);

					int32 SecCausticVerts = 0;
					int32 SecPostBindDriftVerts = 0;
					int32 SecInvertedNormalVerts = 0;
					int32 SecCheckedNormalVerts = 0;
					FVector WorstCausticLoc = FVector::ZeroVector;
					FVector WorstDriftLoc = FVector::ZeroVector;

					for (uint32 LocalV = 0; LocalV < Sec.NumVertices; ++LocalV)
					{
						const uint32 GlobalV = Sec.BaseVertexIndex + LocalV;
						const bool bValidGlobalV = bCanReadRestPos && (GlobalV < NumRenderV);
						const FVector3f RestRenderP = bValidGlobalV ? RestPosVB.VertexPosition(GlobalV) : FVector3f::ZeroVector;

						bool bVertCaustic = false;
						double WeightedBlendAccum = 0.0;
						double TotalSlotWeightSum = 0.0;
						double WSum = 0.0;
						int32 ActiveInfCount = 0;
						FVector AccReprojPos = FVector::ZeroVector;
						FVector AccReprojNorm = FVector::ZeroVector;
						FVector AccReprojTan = FVector::ZeroVector;
						FVector AccDriverCentroid = FVector::ZeroVector;
						bool bCanReconstruct = (SecPhys != nullptr && NumSecSimV >= 3 && SecPhys->Normals.Num() == NumSecSimV);

						for (uint32 ci = 0; ci < NumInf; ++ci)
						{
							const FMeshToMeshVertData& Entry = Mapping[LocalV * NumInf + ci];
							const float W = (NumInf > 1) ? Entry.Weight : 1.0f;
							if (!FMath::IsFinite(W))
							{
								bVertCaustic = true;
								continue;
							}
							if (W > 1.0e-5f)
							{
								TotalSlotWeightSum += static_cast<double>(W);
							}
							if (Entry.SourceMeshVertIndices[3] >= 0xFFFF)
							{
								continue; // Intentional FIXED_VERTEX_INDEX static/kinematic sentinel (0 sim contribution)
							}
							if (NumInf > 1 && W <= 1.0e-5f)
							{
								continue;
							}

							++ActiveInfCount;
							const FVector4f& PB = Entry.PositionBaryCoordsAndDist;
							const FVector4f& NB = Entry.NormalBaryCoordsAndDist;
							const FVector4f& TB = Entry.TangentBaryCoordsAndDist;
							if (PB.ContainsNaN() || NB.ContainsNaN() || TB.ContainsNaN() ||
								!FMath::IsFinite(PB.W) || !FMath::IsFinite(NB.W) || !FMath::IsFinite(TB.W))
							{
								bVertCaustic = true;
								bCanReconstruct = false;
								continue;
							}

							const float BaryAbs = FMath::Max3(FMath::Abs(PB.X), FMath::Abs(PB.Y), FMath::Abs(PB.Z));
							const float NormTanBaryAbs = FMath::Max(
								FMath::Max3(FMath::Abs(NB.X), FMath::Abs(NB.Y), FMath::Abs(NB.Z)),
								FMath::Max3(FMath::Abs(TB.X), FMath::Abs(TB.Y), FMath::Abs(TB.Z)));
							const float DistAbs = FMath::Max3(FMath::Abs(PB.W), FMath::Abs(NB.W), FMath::Abs(TB.W));
							Report.MaxMappingBarycentricAbs = FMath::Max(Report.MaxMappingBarycentricAbs, BaryAbs);
							Report.MaxMappingNormalDistCm = FMath::Max(Report.MaxMappingNormalDistCm, DistAbs);

							const float BarySum = PB.X + PB.Y + PB.Z;
							if (PB.X < -0.50f || PB.X > 1.50f ||
								PB.Y < -0.50f || PB.Y > 1.50f ||
								PB.Z < -0.50f || PB.Z > 1.50f ||
								FMath::Abs(BarySum - 1.0f) > 0.25f ||
								NormTanBaryAbs > 35.0f ||
								FMath::Abs(PB.W) > MaxAllowedNormalOffsetCm ||
								DistAbs > MaxAllowedNormalOffsetCm * 2.0f)
							{
								bVertCaustic = true;
							}

							const int32 I0 = static_cast<int32>(Entry.SourceMeshVertIndices[0]);
							const int32 I1 = static_cast<int32>(Entry.SourceMeshVertIndices[1]);
							const int32 I2 = static_cast<int32>(Entry.SourceMeshVertIndices[2]);
							if (SecPhys != nullptr && (I0 < 0 || I0 >= NumSecSimV || I1 < 0 || I1 >= NumSecSimV || I2 < 0 || I2 >= NumSecSimV))
							{
								bVertCaustic = true;
								bCanReconstruct = false;
								continue;
							}

							const double SimBlend = FMath::Clamp(1.0 - static_cast<double>(Entry.SourceMeshVertIndices[3]) / 65535.0, 0.0, 1.0);
							WeightedBlendAccum += static_cast<double>(W) * SimBlend;
							WSum += static_cast<double>(W);

							if (bCanReconstruct)
							{
								// Match UE 5.9 ClothingMeshUtils.cpp:1044 & GpuSkinCacheComputeShader.usf:310-325:
								// ChaosClothingSimulation.cpp:822 negates particle normals (-PhysMesh.Normals) before uploading to GPU!
								const FVector A(SecPhys->Vertices[I0]);
								const FVector B(SecPhys->Vertices[I1]);
								const FVector C(SecPhys->Vertices[I2]);
								const FVector NA(-SecPhys->Normals[I0]);
								const FVector NBv(-SecPhys->Normals[I1]);
								const FVector NC(-SecPhys->Normals[I2]);
								const double TriBZ = 1.0 - static_cast<double>(PB.X) - static_cast<double>(PB.Y);
								const FVector SimP =
									static_cast<double>(PB.X) * (A + NA * static_cast<double>(PB.W)) +
									static_cast<double>(PB.Y) * (B + NBv * static_cast<double>(PB.W)) +
									TriBZ * (C + NC * static_cast<double>(PB.W));
								const FVector NormP =
									static_cast<double>(NB.X) * (A + NA * static_cast<double>(NB.W)) +
									static_cast<double>(NB.Y) * (B + NBv * static_cast<double>(NB.W)) +
									static_cast<double>(NB.Z) * (C + NC * static_cast<double>(NB.W));
								const FVector TanP =
									static_cast<double>(TB.X) * (A + NA * static_cast<double>(TB.W)) +
									static_cast<double>(TB.Y) * (B + NBv * static_cast<double>(TB.W)) +
									static_cast<double>(TB.Z) * (C + NC * static_cast<double>(TB.W));
								const FVector BaseTriP =
									FMath::Clamp(static_cast<double>(PB.X), 0.0, 1.0) * A +
									FMath::Clamp(static_cast<double>(PB.Y), 0.0, 1.0) * B +
									FMath::Clamp(TriBZ, 0.0, 1.0) * C;

								AccReprojPos += static_cast<double>(W) * SimP;
								AccReprojNorm += static_cast<double>(W) * NormP;
								AccReprojTan += static_cast<double>(W) * TanP;
								AccDriverCentroid += static_cast<double>(W) * BaseTriP;
							}
						}

						if (ActiveInfCount > 0)
						{
							++Report.AuditedMappedRenderVertexCount;
							// Match GpuSkinCacheComputeShader.usf ClothWeight accumulation (sum of Data.Weight * SimBlend across active influences,
							// normalized only when TotalSlotWeightSum > 1.0 so unused 0xFFFF padding slots with Weight=0 never dilute dynamic blend!).
							const double NormDenom = FMath::Max(1.0, TotalSlotWeightSum);
							LocalSimBlend[LocalV] = static_cast<float>(FMath::Clamp(WeightedBlendAccum / NormDenom, 0.0, 1.0));
						}

						if (ActiveInfCount > 0 && bCanReconstruct && WSum > 1.0e-5)
						{
							const double InvW = 1.0 / WSum;
							const FVector ReprojPos = AccReprojPos * InvW;
							const FVector ReprojNormPt = AccReprojNorm * InvW;
							const FVector ReprojTanPt = AccReprojTan * InvW;
							LocalDriverPos[LocalV] = FVector3f(AccDriverCentroid * InvW);
							LocalHasDriverPos[LocalV] = true;

							// GpuSkinCacheComputeShader.usf:333: normalize(TangentPosition - SimulatedPosition) -> NaN if collapsed!
							if ((ReprojTanPt - ReprojPos).SizeSquared() <= 1.0e-10 || (ReprojNormPt - ReprojPos).SizeSquared() <= 1.0e-10)
							{
								bVertCaustic = true;
							}

							if (bValidGlobalV && !RestRenderP.ContainsNaN() && !ReprojPos.ContainsNaN())
							{
								// Scale rest-to-proxy drift by effective cloth blend (|Lerp(RestP, ReprojPos, ClothWeight) - RestP|)
								// so feathered mostly-kinematic transition vertices stay proportional to their actual simulated displacement!
								const float EffectiveDriftMm = static_cast<float>(
									FVector::Dist(FVector(RestRenderP), ReprojPos) * 10.0 * static_cast<double>(LocalSimBlend[LocalV]));
								if (FMath::IsFinite(EffectiveDriftMm))
								{
									if (EffectiveDriftMm > Report.MaxPostBindRestDriftMm)
									{
										Report.MaxPostBindRestDriftMm = EffectiveDriftMm;
										WorstDriftLoc = FVector(RestRenderP);
									}
									if (EffectiveDriftMm > MaxAllowedRestDriftMm)
									{
										++SecPostBindDriftVerts;
									}
								}
							}

							if (bCanReadRestNorm && GlobalV < NumRenderV && LocalSimBlend[LocalV] >= 0.15f)
							{
								const FVector4f RawTZ = RestSMVB.VertexTangentZ(GlobalV);
								const FVector AuthN = FVector(RawTZ.X, RawTZ.Y, RawTZ.Z).GetSafeNormal();
								const FVector ShaderClothN = (ReprojNormPt - ReprojPos).GetSafeNormal();
								if (!AuthN.IsNearlyZero() && !ShaderClothN.IsNearlyZero())
								{
									++SecCheckedNormalVerts;
									if (FVector::DotProduct(ShaderClothN, AuthN) < -0.25)
									{
										++SecInvertedNormalVerts;
									}
								}
							}
						}

						if (bVertCaustic)
						{
							++SecCausticVerts;
							if (bValidGlobalV && !RestRenderP.ContainsNaN())
							{
								WorstCausticLoc = FVector(RestRenderP);
							}
						}
					}

					Report.CausticMappingVertexCount += SecCausticVerts;
					Report.PostBindDriftVertexCount += SecPostBindDriftVerts;
					if (SecCheckedNormalVerts >= 12 && SecInvertedNormalVerts >= 8 && (SecInvertedNormalVerts * 20 >= SecCheckedNormalVerts))
					{
						Report.InvertedMappingNormalVertexCount += SecInvertedNormalVerts;
						FClothSolverOffender Off;
						Off.AssetOrSectionName = FString::Printf(TEXT("Section[%d]"), SecIdx);
						Off.IssueType = TEXT("INVERTED_MAPPING_NORMAL_SIGN");
						Off.SeverityValue = static_cast<float>(SecInvertedNormalVerts);
						Off.Detail = FString::Printf(TEXT("Section[%d] ClothMappingDataLODs encodes inverted normal sign on %d/%d mapped vertices (UE 5.9 expects -OutwardSimTriN in GetPointBaryAndDist)."),
							SecIdx, SecInvertedNormalVerts, SecCheckedNormalVerts);
						Offenders.Add(MoveTemp(Off));
					}
					if (SecCausticVerts > 0)
					{
						FClothSolverOffender Off;
						Off.AssetOrSectionName = FString::Printf(TEXT("Section[%d]"), SecIdx);
						Off.IssueType = TEXT("CAUSTIC_MESH_TO_MESH_MAPPING");
						Off.SeverityValue = FMath::Max(Report.MaxMappingBarycentricAbs, Report.MaxMappingNormalDistCm);
						Off.LocationCm = WorstCausticLoc;
						Off.Detail = FString::Printf(TEXT("Section[%d] has %d caustic/degenerate FMeshToMeshVertData entries (Max|Bary|=%.2f, Max|Dist|=%.2f cm)."),
							SecIdx, SecCausticVerts, Report.MaxMappingBarycentricAbs, Report.MaxMappingNormalDistCm);
						Offenders.Add(MoveTemp(Off));
					}
					if (SecPostBindDriftVerts >= 4)
					{
						FClothSolverOffender Off;
						Off.AssetOrSectionName = FString::Printf(TEXT("Section[%d]"), SecIdx);
						Off.IssueType = TEXT("POST_BIND_REST_DRIFT");
						Off.SeverityValue = Report.MaxPostBindRestDriftMm;
						Off.LocationCm = WorstDriftLoc;
						Off.Detail = FString::Printf(TEXT("Section[%d] render rest positions drifted up to %.1f mm (%d verts > %.0f mm) from bound ClothMappingDataLODs reprojection."),
							SecIdx, Report.MaxPostBindRestDriftMm, SecPostBindDriftVerts, MaxAllowedRestDriftMm);
						Offenders.Add(MoveTemp(Off));
					}

					// Unwelded sewing-seam tear risk (same-asset chart-boundary GlobalSeamGrid catches seams within & across material sections
					// without falsely pairing separate clothing assets, interior overlapping layers, or opposite-facing inner/outer double walls)
					// + UV-seam-welded Isolated 0xFFFF static pin pucker + Abrupt kinematic transition cliff
					if (bCanReadRestPos && Sec.BaseVertexIndex + Sec.NumVertices <= NumRenderV)
					{
						const bool bHasRawTopology = (MapIB && Sec.NumTriangles >= 1 && Sec.BaseIndex + Sec.NumTriangles * 3u <= NumMapIdx);
						TBitArray<> IsRawOpenBorder(!bHasRawTopology, static_cast<int32>(Sec.NumVertices));
						TArray<FVector3f> LocalChartInwardAccum;
						LocalChartInwardAccum.Init(FVector3f::ZeroVector, Sec.NumVertices);
						auto AccumulateRawOpenBorderInwardVectors = [&](const TMap<uint64, int32>& InRawEdgeUse)
						{
							for (uint32 t = 0; t < Sec.NumTriangles; ++t)
							{
								const uint32 g0 = MapIB->Get(Sec.BaseIndex + t * 3u);
								const uint32 g1 = MapIB->Get(Sec.BaseIndex + t * 3u + 1u);
								const uint32 g2 = MapIB->Get(Sec.BaseIndex + t * 3u + 2u);
								if (g0 < Sec.BaseVertexIndex || g1 < Sec.BaseVertexIndex || g2 < Sec.BaseVertexIndex) continue;
								const uint32 l0 = g0 - Sec.BaseVertexIndex;
								const uint32 l1 = g1 - Sec.BaseVertexIndex;
								const uint32 l2 = g2 - Sec.BaseVertexIndex;
								if (l0 >= Sec.NumVertices || l1 >= Sec.NumVertices || l2 >= Sec.NumVertices) continue;
								const uint32 Edges[3][3] = { { l0, l1, l2 }, { l1, l2, l0 }, { l2, l0, l1 } };
								for (int32 e = 0; e < 3; ++e)
								{
									const uint32 u = Edges[e][0], w = Edges[e][1], opp = Edges[e][2];
									if (u == w || InRawEdgeUse.FindRef(MakeEdgeKey(static_cast<int32>(u), static_cast<int32>(w))) != 1) continue;
									const FVector3f Pu = RestPosVB.VertexPosition(Sec.BaseVertexIndex + u);
									const FVector3f Pw = RestPosVB.VertexPosition(Sec.BaseVertexIndex + w);
									const FVector3f Popp = RestPosVB.VertexPosition(Sec.BaseVertexIndex + opp);
									if (Pu.ContainsNaN() || Pw.ContainsNaN() || Popp.ContainsNaN()) continue;
									const FVector3f EdgeDir = (Pw - Pu).GetSafeNormal();
									if (EdgeDir.IsNearlyZero()) continue;
									const FVector3f ToOpp = Popp - 0.5f * (Pu + Pw);
									const FVector3f Inward = (ToOpp - EdgeDir * FVector3f::DotProduct(ToOpp, EdgeDir)).GetSafeNormal();
									if (!Inward.IsNearlyZero())
									{
										LocalChartInwardAccum[u] += Inward;
										LocalChartInwardAccum[w] += Inward;
									}
								}
							}
						};

						// 1. Build position-welded (UV-seam-invariant) canonical neighborhood + raw chart-border mask first
						if (bHasRawTopology && Sec.NumTriangles >= 4)
						{
							constexpr float UvWeldTolCm = 0.005f;
							constexpr float UvWeldTolSq = UvWeldTolCm * UvWeldTolCm;
							TArray<int32> PosCanon;
							PosCanon.Init(INDEX_NONE, Sec.NumVertices);
							TArray<FVector3f> CanonRestP;
							TArray<float> CanonMaxSimBlend;
							TMap<FIntVector, TArray<int32>> UvWeldGrid;
							for (uint32 lv = 0; lv < Sec.NumVertices; ++lv)
							{
								const FVector3f P = RestPosVB.VertexPosition(Sec.BaseVertexIndex + lv);
								if (P.ContainsNaN() || P.GetAbsMax() >= 1.0e5f) continue;
								const FIntVector C = QuantizeCell(P, UvWeldTolCm);
								int32 Found = INDEX_NONE;
								for (int32 dx = -1; dx <= 1 && Found == INDEX_NONE; ++dx)
								{
									for (int32 dy = -1; dy <= 1 && Found == INDEX_NONE; ++dy)
									{
										for (int32 dz = -1; dz <= 1 && Found == INDEX_NONE; ++dz)
										{
											if (const TArray<int32>* B = UvWeldGrid.Find(C + FIntVector(dx, dy, dz)))
											{
												for (int32 Cand : *B)
												{
													if (FVector3f::DistSquared(P, CanonRestP[Cand]) <= UvWeldTolSq) { Found = Cand; break; }
												}
											}
										}
									}
								}
								if (Found == INDEX_NONE)
								{
									Found = CanonRestP.Add(P);
									CanonMaxSimBlend.Add(LocalSimBlend[lv]);
									UvWeldGrid.FindOrAdd(C).Add(Found);
								}
								else
								{
									CanonMaxSimBlend[Found] = FMath::Max(CanonMaxSimBlend[Found], LocalSimBlend[lv]);
								}
								PosCanon[lv] = Found;
							}

							const int32 NumCanonV = CanonRestP.Num();
							TArray<TArray<int32, TInlineAllocator<8>>> CanonAdj;
							CanonAdj.SetNum(NumCanonV);
							TMap<uint64, int32> WeldedEdgeUse;
							TMap<uint64, int32> RawEdgeUse;
							int32 SecCliffEdges = 0;
							int32 SecTransitionEdges = 0;
							for (uint32 t = 0; t < Sec.NumTriangles; ++t)
							{
								const uint32 g0 = MapIB->Get(Sec.BaseIndex + t * 3u);
								const uint32 g1 = MapIB->Get(Sec.BaseIndex + t * 3u + 1u);
								const uint32 g2 = MapIB->Get(Sec.BaseIndex + t * 3u + 2u);
								if (g0 < Sec.BaseVertexIndex || g1 < Sec.BaseVertexIndex || g2 < Sec.BaseVertexIndex) continue;
								const uint32 l0 = g0 - Sec.BaseVertexIndex;
								const uint32 l1 = g1 - Sec.BaseVertexIndex;
								const uint32 l2 = g2 - Sec.BaseVertexIndex;
								if (l0 >= Sec.NumVertices || l1 >= Sec.NumVertices || l2 >= Sec.NumVertices) continue;
								const uint32 Pairs[3][2] = { { l0, l1 }, { l1, l2 }, { l2, l0 } };
								for (int32 p = 0; p < 3; ++p)
								{
									const uint32 u = Pairs[p][0], w = Pairs[p][1];
									if (u == w) continue;
									++RawEdgeUse.FindOrAdd(MakeEdgeKey(static_cast<int32>(u), static_cast<int32>(w)));
									const int32 cu = PosCanon[u], cw = PosCanon[w];
									if (cu != INDEX_NONE && cw != INDEX_NONE && cu != cw)
									{
										CanonAdj[cu].AddUnique(cw);
										CanonAdj[cw].AddUnique(cu);
										++WeldedEdgeUse.FindOrAdd(MakeEdgeKey(cu, cw));
									}
								}
							}
							for (const auto& EKV : RawEdgeUse)
							{
								const uint32 u = static_cast<uint32>(EKV.Key & 0xFFFFFFFFull);
								const uint32 w = static_cast<uint32>(EKV.Key >> 32);
								if (u < Sec.NumVertices && w < Sec.NumVertices)
								{
									if (EKV.Value == 1)
									{
										IsRawOpenBorder[static_cast<int32>(u)] = true;
										IsRawOpenBorder[static_cast<int32>(w)] = true;
									}
									const float Diff = FMath::Abs(LocalSimBlend[u] - LocalSimBlend[w]);
									if (Diff > 0.05f) ++SecTransitionEdges;
									if (Diff > 0.88f) ++SecCliffEdges;
								}
							}
							AccumulateRawOpenBorderInwardVectors(RawEdgeUse);

							// Only true geometric 1-manifold open cloth borders (WeldedEdgeUse == 1) are open borders;
							// internal UV-split seam vertices have WeldedEdgeUse >= 2 and full welded CanonAdj rings across the UV seam!
							TBitArray<> IsCanonOpenBorder(false, FMath::Max(NumCanonV, 1));
							for (const auto& WKV : WeldedEdgeUse)
							{
								if (WKV.Value == 1)
								{
									const int32 cu = static_cast<int32>(WKV.Key & 0xFFFFFFFFull);
									const int32 cw = static_cast<int32>(WKV.Key >> 32);
									if (cu >= 0 && cu < NumCanonV) IsCanonOpenBorder[cu] = true;
									if (cw >= 0 && cw < NumCanonV) IsCanonOpenBorder[cw] = true;
								}
							}

							int32 SecIsolatedStaticPins = 0;
							FVector WorstPuckerLoc = FVector::ZeroVector;
							for (int32 cv = 0; cv < NumCanonV; ++cv)
							{
								if (IsCanonOpenBorder[cv] || CanonMaxSimBlend[cv] > 0.02f || CanonAdj[cv].Num() < 3) continue;
								int32 DynNbrs = 0;
								for (int32 nb : CanonAdj[cv])
								{
									if (nb >= 0 && nb < NumCanonV && CanonMaxSimBlend[nb] >= 0.50f) ++DynNbrs;
								}
								if (DynNbrs * 4 >= CanonAdj[cv].Num() * 3)
								{
									++SecIsolatedStaticPins;
									WorstPuckerLoc = FVector(CanonRestP[cv]);
								}
							}
							Report.IsolatedStaticPinVertexCount += SecIsolatedStaticPins;
							if (SecIsolatedStaticPins > 0)
							{
								FClothSolverOffender Off;
								Off.AssetOrSectionName = FString::Printf(TEXT("Section[%d]"), SecIdx);
								Off.IssueType = TEXT("ISOLATED_STATIC_PIN_PUCKER");
								Off.SeverityValue = static_cast<float>(SecIsolatedStaticPins);
								Off.LocationCm = WorstPuckerLoc;
								Off.Detail = FString::Printf(TEXT("Section[%d] has %d isolated interior 0xFFFF static vertex pin(s) surrounded by dynamic cloth (raycast-miss pucker hole)."),
									SecIdx, SecIsolatedStaticPins);
								Offenders.Add(MoveTemp(Off));
							}
							// Only flag an abrupt transition cliff when >= 16 boundary edges jump 0->1 AND >= 80% of all transition edges are unfeathered binary cliffs!
							if (SecCliffEdges >= 16 && SecCliffEdges * 5 >= SecTransitionEdges * 4)
							{
								Report.AbruptKinematicCliffEdgeCount += SecCliffEdges;
								FClothSolverOffender Off;
								Off.AssetOrSectionName = FString::Printf(TEXT("Section[%d]"), SecIdx);
								Off.IssueType = TEXT("ABRUPT_KINEMATIC_CLIFF");
								Off.SeverityValue = static_cast<float>(SecCliffEdges);
								Off.Detail = FString::Printf(TEXT("Section[%d] has an unfeathered binary kinematic-to-dynamic SimBlend cliff across %d/%d transition edges."),
									SecIdx, SecCliffEdges, SecTransitionEdges);
								Offenders.Add(MoveTemp(Off));
							}
						}
						else if (bHasRawTopology)
						{
							TMap<uint64, int32> SmallRawEdgeUse;
							for (uint32 t = 0; t < Sec.NumTriangles; ++t)
							{
								const uint32 g0 = MapIB->Get(Sec.BaseIndex + t * 3u);
								const uint32 g1 = MapIB->Get(Sec.BaseIndex + t * 3u + 1u);
								const uint32 g2 = MapIB->Get(Sec.BaseIndex + t * 3u + 2u);
								if (g0 < Sec.BaseVertexIndex || g1 < Sec.BaseVertexIndex || g2 < Sec.BaseVertexIndex) continue;
								const uint32 l0 = g0 - Sec.BaseVertexIndex;
								const uint32 l1 = g1 - Sec.BaseVertexIndex;
								const uint32 l2 = g2 - Sec.BaseVertexIndex;
								if (l0 >= Sec.NumVertices || l1 >= Sec.NumVertices || l2 >= Sec.NumVertices) continue;
								const uint32 Pairs[3][2] = { { l0, l1 }, { l1, l2 }, { l2, l0 } };
								for (int32 p = 0; p < 3; ++p)
								{
									if (Pairs[p][0] != Pairs[p][1])
									{
										++SmallRawEdgeUse.FindOrAdd(MakeEdgeKey(static_cast<int32>(Pairs[p][0]), static_cast<int32>(Pairs[p][1])));
									}
								}
							}
							for (const auto& EKV : SmallRawEdgeUse)
							{
								if (EKV.Value == 1)
								{
									const uint32 u = static_cast<uint32>(EKV.Key & 0xFFFFFFFFull);
									const uint32 w = static_cast<uint32>(EKV.Key >> 32);
									if (u < Sec.NumVertices) IsRawOpenBorder[static_cast<int32>(u)] = true;
									if (w < Sec.NumVertices) IsRawOpenBorder[static_cast<int32>(w)] = true;
								}
							}
							AccumulateRawOpenBorderInwardVectors(SmallRawEdgeUse);
						}

						// 2. Unwelded panel sewing-seam check across raw chart-boundary vertices belonging to the same clothing asset & orientation
						const double MaxSeamDriverJumpCm = FMath::Max(4.0, 3.0 * MedianSimEdgeCm);
						int32 SecTearPairs = 0;
						FVector WorstTearLoc = FVector::ZeroVector;

						for (uint32 LocalV = 0; LocalV < Sec.NumVertices; ++LocalV)
						{
							if (!IsRawOpenBorder[static_cast<int32>(LocalV)]) continue;
							const uint32 GlobalV = Sec.BaseVertexIndex + LocalV;
							const FVector3f P = RestPosVB.VertexPosition(GlobalV);
							if (P.ContainsNaN() || P.GetAbsMax() >= 1.0e5f) continue;

							bool bHasRestNorm = false;
							FVector3f RestNorm = FVector3f::ZeroVector;
							if (bCanReadRestNorm && GlobalV < NumRenderV)
							{
								const FVector4f RawTZ = RestSMVB.VertexTangentZ(GlobalV);
								RestNorm = FVector3f(RawTZ.X, RawTZ.Y, RawTZ.Z).GetSafeNormal();
								bHasRestNorm = !RestNorm.IsNearlyZero();
							}
							const FVector3f ChartInward = LocalChartInwardAccum[LocalV].GetSafeNormal();
							const bool bHasChartInward = !ChartInward.IsNearlyZero();

							const FIntVector C = QuantizeCell(P, SeamWeldTolCm);
							for (int32 dx = -1; dx <= 1; ++dx)
							{
								for (int32 dy = -1; dy <= 1; ++dy)
								{
									for (int32 dz = -1; dz <= 1; ++dz)
									{
										if (const TArray<FGlobalClothSeamVert>* Bucket = GlobalSeamGrid.Find(C + FIntVector(dx, dy, dz)))
										{
											for (const FGlobalClothSeamVert& Other : *Bucket)
											{
												if (Other.ClothAssetIndex != RawSecAssetIdx || Other.ClothLodIndex != SecClothLod) continue;
												if (FVector3f::DistSquared(P, Other.Pos) > SeamWeldTolSq) continue;
												if (bHasRestNorm && Other.bHasRestNormal && FVector3f::DotProduct(RestNorm, Other.RestNormal) < -0.15f)
												{
													// Distinguish a double-wall inner-lining vs outer-shell open border (where BOTH sheets extend
													// into the same parallel interior direction from the hem/cuff rim, Dot(InwardA, InwardB) > 0.78)
													// from a sharp creased/pleated panel stitch (where the two stitched panels extend onto opposite
													// sides of the stitch line, Dot(InwardA, InwardB) <= 0.78 up to ~142 deg crease).
													const bool bIsDoubleWallParallelBorder = (bHasChartInward && Other.bHasChartInward)
														? (FVector3f::DotProduct(ChartInward, Other.ChartInwardDir) > 0.78f)
														: (FVector3f::DotProduct(RestNorm, Other.RestNormal) < -0.85f);
													if (bIsDoubleWallParallelBorder)
													{
														continue;
													}
												}
												const float BlendA = LocalSimBlend[LocalV];
												const float BlendB = Other.SimBlend;
												const bool bStaticVsDynamicTear =
													(BlendA <= 0.05f && BlendB >= 0.45f) ||
													(BlendB <= 0.05f && BlendA >= 0.45f);
												float DriverJumpCm = 0.0f;
												if (LocalHasDriverPos[LocalV] && Other.bHasDriver && BlendA > 0.1f && BlendB > 0.1f)
												{
													DriverJumpCm = FVector3f::Dist(LocalDriverPos[LocalV], Other.DriverPos);
												}
												if (DriverJumpCm > Report.MaxSeamMappingDriverJumpCm)
												{
													Report.MaxSeamMappingDriverJumpCm = DriverJumpCm;
												}
												const double PairJumpLimit = FMath::Min(MaxSeamDriverJumpCm, Other.MaxJumpCm);
												if (bStaticVsDynamicTear || static_cast<double>(DriverJumpCm) > PairJumpLimit)
												{
													++SecTearPairs;
													WorstTearLoc = FVector(P);
												}
											}
										}
									}
								}
							}
							GlobalSeamGrid.FindOrAdd(C).Add({
								SecIdx,
								RawSecAssetIdx,
								SecClothLod,
								P,
								bHasRestNorm,
								RestNorm,
								bHasChartInward,
								ChartInward,
								LocalSimBlend[LocalV],
								LocalHasDriverPos[LocalV],
								LocalDriverPos[LocalV],
								MaxSeamDriverJumpCm
							});
						}
						Report.UnweldedSeamTearPairCount += SecTearPairs;
						if (SecTearPairs > 0)
						{
							FClothSolverOffender Off;
							Off.AssetOrSectionName = FString::Printf(TEXT("Section[%d]"), SecIdx);
							Off.IssueType = TEXT("UNWELDED_SEAM_TEAR_RISK");
							Off.SeverityValue = FMath::Max(Report.MaxSeamMappingDriverJumpCm, static_cast<float>(SecTearPairs));
							Off.LocationCm = WorstTearLoc;
							Off.Detail = FString::Printf(TEXT("Section[%d] has %d unwelded sewing-seam vertex pairs bound to disjoint sim triangles or static-vs-dynamic pins (max driver jump %.1f cm)."),
								SecIdx, SecTearPairs, Report.MaxSeamMappingDriverJumpCm);
							Offenders.Add(MoveTemp(Off));
						}
					}
				}

				if (TotalClothSectionRenderVerts > 0 && Report.SimVertexCount > 0)
				{
					Report.SimToRenderVertexRatio = static_cast<float>(Report.SimVertexCount) / static_cast<float>(TotalClothSectionRenderVerts);
				}
			}
		}
		if (Report.DynamicVertexCount > 6000 && Report.SimToRenderVertexRatio > 0.85f)
		{
			FClothSolverOffender Off;
			Off.AssetOrSectionName = Report.TargetName;
			Off.IssueType = TEXT("UNPROXIED_HIGH_POLY_SIM");
			Off.SeverityValue = static_cast<float>(Report.DynamicVertexCount);
			Off.Detail = FString::Printf(TEXT("%s simulates %d dynamic cloth particles directly at %.0f%% of render vertex density without a coarse simulation proxy."),
				*Report.TargetName, Report.DynamicVertexCount, Report.SimToRenderVertexRatio * 100.0f);
			Offenders.Add(MoveTemp(Off));
		}

		// Finalize tether & double-wall ratios
		if (Report.AuditedTorsoSkirtTetherCount > 0)
		{
			Report.LimbAnchoredTetherRatio = static_cast<float>(Report.LimbAnchoredTetherCount) / static_cast<float>(Report.AuditedTorsoSkirtTetherCount);
			int32 BestC = 0;
			for (const auto& KV : GlobalLimbAnchorBoneCounts)
			{
				if (KV.Value > BestC) { BestC = KV.Value; Report.WorstLimbAnchorBoneName = KV.Key.ToString(); }
			}
		}
		if (Report.PairedDoubleWallVertCount > 0)
		{
			Report.DoubleWallPinDesyncRatio = static_cast<float>(Report.DoubleWallPinDesyncCount) / static_cast<float>(Report.PairedDoubleWallVertCount);
		}

		// Optional Live GPU VRAM readback fallback on ClothComp ONLY when no compiled sim mesh exists
		// (when bHasValidSimMesh is true, EvalPos/EvalIdx use CombinedLivePos/CombinedIndices directly so
		// we must not run a discarded GPU FCaptureSession or falsely set Report.bUsedHardwareRhi = true).
		const bool bHasValidSimMesh = (CombinedLivePos.Num() >= 3 && CombinedIndices.Num() >= 3);
		TArray<FVector3f> RenderLivePos;
		TArray<uint32> RenderIndices;
		if (WeakClothComp.IsValid() && !bHasValidSimMesh)
		{
			FActualGpuMeshReadbackData VramData;
			bool bGotVram = false;
			const bool bHardwareRhi = (!GUsingNullRHI && GDynamicRHI != nullptr && FApp::CanEverRender());
			if (bHardwareRhi && WeakClothComp->GetWorld() != nullptr && WeakClothComp->IsRegistered())
			{
				FCaptureSession Session(WeakClothComp->GetWorld(), 256, /*bInEnableHardwareRhi=*/true);
				USkinnedMeshComponent* PreBody = Cast<USkinnedMeshComponent>(OptionalUnderlyingBodyComponent);
				if (!IsValid(PreBody))
				{
					PreBody = FindCompanionBodySkinnedComponent(WeakClothComp.Get());
				}
				USkinnedMeshComponent* PreFace = PreBody ? FindCompanionFaceSkinnedComponent(PreBody) : nullptr;
				TArray<UPrimitiveComponent*> Comps;
				if (IsValid(PreBody) && PreBody != WeakClothComp.Get()) Comps.AddUnique(PreBody);
				if (IsValid(PreFace) && PreFace != WeakClothComp.Get()) Comps.AddUnique(PreFace);
				Comps.AddUnique(WeakClothComp.Get());
				Session.PrepareFrameForComponents(Comps);
				if (IsValid(PreBody) && PreBody != WeakClothComp.Get())
				{
					(void)Session.GetOrReadGeometry(PreBody);
				}
				if (IsValid(PreFace) && PreFace != WeakClothComp.Get())
				{
					(void)Session.GetOrReadGeometry(PreFace);
				}
				if (WeakClothComp.IsValid())
				{
					if (const FActualGpuMeshReadbackData* GpuPtr = Session.GetOrReadGeometry(WeakClothComp.Get()))
					{
						VramData = *GpuPtr;
						bGotVram = (VramData.WorldPositions.Num() >= 3 && VramData.Indices.Num() >= 3);
					}
				}
			}
			if (!bGotVram && WeakClothComp.IsValid())
			{
				bGotVram = ReadActualGpuSkinCacheGeometryForComponent(WeakClothComp.Get(), VramData) &&
					VramData.WorldPositions.Num() >= 3 && VramData.Indices.Num() >= 3;
			}
			if (bGotVram && WeakClothComp.IsValid())
			{
				const FMatrix CompToWorldMat = WeakClothComp->GetComponentTransform().ToMatrixWithScale();
				if (FMath::IsFinite(CompToWorldMat.Determinant()) && FMath::Abs(CompToWorldMat.Determinant()) > 1.0e-12)
				{
					Report.bUsedHardwareRhi = VramData.bReadFromGpuVram;
					const FMatrix WorldToCompMat = CompToWorldMat.Inverse();
					const int32 NumRV = VramData.WorldPositions.Num();
					RenderLivePos.SetNumUninitialized(NumRV);
					for (int32 v = 0; v < NumRV; ++v)
					{
						const FVector LocP = WorldToCompMat.TransformPosition(VramData.WorldPositions[v]);
						RenderLivePos[v] = FVector3f(LocP);
					}
					const bool bHasMask = (VramData.ValidSectionVertexMask.Num() == NumRV);
					// When auditing a SkeletalMesh with compiled UClothingAssetCommon sections, restrict fallback render
					// triangles strictly to clothing-enabled render sections so rigid non-cloth body/armor/hair sections
					// never pollute Self-Fold Gash or Inter-Thigh Suction!
					TBitArray<> ClothRenderVertMask;
					bool bFilterToClothSections = false;
					if (VramData.bVerticesInRenderOrder)
					{
						if (const FSkeletalMeshRenderData* RD = ClothSkinnedAsset->GetResourceForRendering();
							RD && RD->LODRenderData.IsValidIndex(VramData.ActiveLOD))
						{
							const FSkeletalMeshLODRenderData& LodRD = RD->LODRenderData[VramData.ActiveLOD];
							for (const FSkelMeshRenderSection& Sec : LodRD.RenderSections)
							{
								if (!Sec.bDisabled && Sec.HasClothingData() && Sec.NumVertices > 0)
								{
									if (!bFilterToClothSections)
									{
										ClothRenderVertMask.Init(false, NumRV);
										bFilterToClothSections = true;
									}
									const uint32 StartV = Sec.BaseVertexIndex;
									const uint32 EndV = FMath::Min(StartV + Sec.NumVertices, static_cast<uint32>(NumRV));
									for (uint32 v = StartV; v < EndV; ++v) ClothRenderVertMask[v] = true;
								}
							}
						}
					}
					RenderIndices.Reserve(VramData.Indices.Num());
					for (int32 i = 0; i + 2 < VramData.Indices.Num(); i += 3)
					{
						const uint32 i0 = VramData.Indices[i], i1 = VramData.Indices[i + 1], i2 = VramData.Indices[i + 2];
						if (i0 < static_cast<uint32>(NumRV) && i1 < static_cast<uint32>(NumRV) && i2 < static_cast<uint32>(NumRV) &&
							(!bHasMask || (VramData.ValidSectionVertexMask[i0] && VramData.ValidSectionVertexMask[i1] && VramData.ValidSectionVertexMask[i2])) &&
							(!bFilterToClothSections || (ClothRenderVertMask[i0] && ClothRenderVertMask[i1] && ClothRenderVertMask[i2])))
						{
							RenderIndices.Add(i0); RenderIndices.Add(i1); RenderIndices.Add(i2);
						}
					}
				}
			}
		}

		// Fail closed if neither CommonAssets nor live GPU VRAM produced usable cloth geometry
		const bool bHasValidRenderMesh = (RenderLivePos.Num() >= 3 && RenderIndices.Num() >= 3);
		if (!bHasValidSimMesh && !bHasValidRenderMesh)
		{
			return FailClosed(TEXT("CLOTH_SOLVER_NO_CLOTH_DATA"), FString::Printf(TEXT("No readable cloth mesh geometry found on %s."), *Report.TargetName));
		}

		// Select paired (EvalPos, EvalIdx): whenever compiled UClothingAssetCommon sim geometry exists (whether live
		// FClothSimulData was consumed or cloth sim is paused in Editor), prefer (CombinedLivePos, CombinedIndices) so
		// exact CombinedIsInnerWall & CombinedIsDynamic masks prevent double-wall rims and kinematic collars from
		// false-firing Self-Fold Gash! Fall back to cloth-section-filtered RenderLivePos only when no sim mesh exists.
		const TArray<FVector3f>& EvalPos = bHasValidSimMesh ? CombinedLivePos : RenderLivePos;
		const TArray<uint32>& EvalIdx = bHasValidSimMesh ? CombinedIndices : RenderIndices;
		const int32 NumEvalV = EvalPos.Num();
		const bool bUseEvalSimMasks = (&EvalPos == &CombinedLivePos &&
			CombinedIsInnerWall.Num() == NumEvalV &&
			CombinedIsDynamic.Num() == NumEvalV);

		// 2. Self-Fold Gash & Rolled-Hem Curl Detection on Dynamic Outer Cloth Shell
		if (NumEvalV >= 3 && EvalIdx.Num() >= 3)
		{
			// Normal-aware 27-neighbor weld on EvalPos
			TArray<int32> Canon;
			Canon.Init(INDEX_NONE, NumEvalV);
			constexpr float WeldTol = 0.045f;
			constexpr float WeldTolSq = WeldTol * WeldTol;
			TMap<FIntVector, TArray<int32>> WeldGrid;
			TArray<FVector3f> CanonP;
			for (int32 v = 0; v < NumEvalV; ++v)
			{
				if (bUseEvalSimMasks && CombinedIsInnerWall[v]) continue;
				const FVector3f& P = EvalPos[v];
				if (P.ContainsNaN() || P.GetAbsMax() >= 1.0e5f) continue;
				const FIntVector C = QuantizeCell(P, WeldTol);
				int32 Found = INDEX_NONE;
				for (int32 dx = -1; dx <= 1 && Found == INDEX_NONE; ++dx)
				{
					for (int32 dy = -1; dy <= 1 && Found == INDEX_NONE; ++dy)
					{
						for (int32 dz = -1; dz <= 1 && Found == INDEX_NONE; ++dz)
						{
							if (const TArray<int32>* Bucket = WeldGrid.Find(C + FIntVector(dx, dy, dz)))
							{
								for (const int32 Cand : *Bucket)
								{
									if (FVector3f::DistSquared(P, CanonP[Cand]) <= WeldTolSq) { Found = Cand; break; }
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
				Canon[v] = Found;
			}

			// Precompute rest-pose edge crease baseline, lowered-arm axillary gusset zones, and lower-skirt drape pleat geometry
			// when evaluating live simulation deltas (so authored 180-deg turn-back rims, lowered-arm armpit folds, and upright
			// vertical ankle drapery pleats on self-colliding woven skirts don't false-fire SELF_FOLD_GASH while horizontal
			// rolled-hem S-curls, self-collision-disabled folds, and crushed/collapsed gashes fire sharply!).
			const bool bHasLiveVsRestBaseline = (bUseEvalSimMasks && Report.bReadLiveClothSimData && CombinedRestPos.Num() == NumEvalV);
			TMap<uint64, float> RestEdgeCreaseDegMap;
			TMap<uint64, float> RestEdgeLenMap;
			if (bHasLiveVsRestBaseline)
			{
				TMap<uint64, TArray<FVector3f, TInlineAllocator<2>>> RestEdgeNorms;
				for (int32 i = 0; i + 2 < EvalIdx.Num(); i += 3)
				{
					const uint32 i0 = EvalIdx[i], i1 = EvalIdx[i + 1], i2 = EvalIdx[i + 2];
					if (i0 >= static_cast<uint32>(NumEvalV) || i1 >= static_cast<uint32>(NumEvalV) || i2 >= static_cast<uint32>(NumEvalV)) continue;
					if (CombinedIsInnerWall[i0] || CombinedIsInnerWall[i1] || CombinedIsInnerWall[i2]) continue;
					const int32 C0 = Canon[i0], C1 = Canon[i1], C2 = Canon[i2];
					if (C0 == INDEX_NONE || C1 == INDEX_NONE || C2 == INDEX_NONE) continue;
					const FVector3f& RP0 = CombinedRestPos[i0], &RP1 = CombinedRestPos[i1], &RP2 = CombinedRestPos[i2];
					const FVector3f RTriN = FVector3f::CrossProduct(RP2 - RP0, RP1 - RP0).GetSafeNormal();
					if (RTriN.IsNearlyZero() || RTriN.ContainsNaN()) continue;
					const int32 Pairs[3][2] = { { C0, C1 }, { C1, C2 }, { C2, C0 } };
					const float Lens[3] = { FVector3f::Dist(RP0, RP1), FVector3f::Dist(RP1, RP2), FVector3f::Dist(RP2, RP0) };
					for (int32 p = 0; p < 3; ++p)
					{
						if (Pairs[p][0] == Pairs[p][1]) continue;
						const uint64 EK = MakeEdgeKey(Pairs[p][0], Pairs[p][1]);
						RestEdgeLenMap.FindOrAdd(EK, Lens[p]);
						auto& RNs = RestEdgeNorms.FindOrAdd(EK);
						for (const FVector3f& PrevRN : RNs)
						{
							const float RDeg = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector3f::DotProduct(PrevRN, RTriN), -1.0f, 1.0f)));
							float& MaxRD = RestEdgeCreaseDegMap.FindOrAdd(EK, 0.0f);
							MaxRD = FMath::Max(MaxRD, RDeg);
						}
						if (RNs.Num() < 4) RNs.Add(RTriN);
					}
				}
			}

			TArray<FVector, TInlineAllocator<2>> LoweredAxillaPocketsCS;
			if (bHasLiveVsRestBaseline && EvalPoseCS.Num() == NumBones)
			{
				const int32 RawCount = FMath::Min(RefSkel.GetRawBoneNum(), NumBones);
				for (int32 b = 0; b < RawCount; ++b)
				{
					const FName BName = RefSkel.GetBoneName(b);
					if (IsHelperBone(BName)) continue;
					const TArray<FString> BToks = TokenizeBoneName(BName);
					if (!HasAnyToken(BToks, { TEXT("upperarm") })) continue;
					int32 ElbowIdx = INDEX_NONE;
					for (int32 cb = b + 1; cb < RawCount; ++cb)
					{
						if (RefSkel.GetParentIndex(cb) == b && !IsHelperBone(RefSkel.GetBoneName(cb)))
						{
							ElbowIdx = cb;
							break;
						}
					}
					if (ElbowIdx != INDEX_NONE)
					{
						const FVector ArmDir = (EvalPoseCS[ElbowIdx].GetLocation() - EvalPoseCS[b].GetLocation()).GetSafeNormal();
						if (FVector::DotProduct(ArmDir, -CharUp) >= 0.45)
						{
							// Armpit crease pocket sits ~3.5 cm below the shoulder socket along the lowered arm
							LoweredAxillaPocketsCS.Add(EvalPoseCS[b].GetLocation() - CharUp * 3.5);
						}
					}
				}
			}
			const double HipHorizonZ = (PelvisIdx != INDEX_NONE && EvalPoseCS.IsValidIndex(PelvisIdx))
				? FVector::DotProduct(EvalPoseCS[PelvisIdx].GetLocation(), CharUp)
				: (CombinedBounds.IsValid ? FVector::DotProduct(CombinedBounds.GetCenter(), CharUp) : 90.0);

			TMap<uint64, TArray<FVector3f, TInlineAllocator<2>>> EdgeTriNormals;
			TMap<uint64, FVector3f> EdgeMidpoint;
			TMap<uint64, FVector3f> EdgeAxisDir;
			TMap<uint64, float> EdgeLiveLenMap;
			TSet<uint64> DynamicEdges;
			TSet<uint64> DynamicEdgesLackingSelfCollision;

			for (int32 i = 0; i + 2 < EvalIdx.Num(); i += 3)
			{
				const uint32 i0 = EvalIdx[i], i1 = EvalIdx[i + 1], i2 = EvalIdx[i + 2];
				if (i0 >= static_cast<uint32>(NumEvalV) || i1 >= static_cast<uint32>(NumEvalV) || i2 >= static_cast<uint32>(NumEvalV)) continue;
				if (bUseEvalSimMasks && (CombinedIsInnerWall[i0] || CombinedIsInnerWall[i1] || CombinedIsInnerWall[i2])) continue;
				const int32 C0 = Canon[i0], C1 = Canon[i1], C2 = Canon[i2];
				if (C0 == INDEX_NONE || C1 == INDEX_NONE || C2 == INDEX_NONE) continue;
				const FVector3f& P0 = EvalPos[i0], &P1 = EvalPos[i1], &P2 = EvalPos[i2];
				const FVector3f TriN = FVector3f::CrossProduct(P2 - P0, P1 - P0).GetSafeNormal();
				if (TriN.IsNearlyZero() || TriN.ContainsNaN()) continue;

				const bool bAnyDyn = (!bUseEvalSimMasks) ||
					CombinedIsDynamic[i0] || CombinedIsDynamic[i1] || CombinedIsDynamic[i2];
				const bool bLacksSelfColl = bUseEvalSimMasks
					? (CombinedHasSelfCollision.Num() == NumEvalV && (!CombinedHasSelfCollision[i0] || !CombinedHasSelfCollision[i1] || !CombinedHasSelfCollision[i2]))
					: (Report.bReflectedChaosConfig && !Report.bReflectedUseSelfCollisions);
				const int32 Pairs[3][2] = { { C0, C1 }, { C1, C2 }, { C2, C0 } };
				const FVector3f Mids[3] = { 0.5f * (P0 + P1), 0.5f * (P1 + P2), 0.5f * (P2 + P0) };
				const FVector3f Dirs[3] = { (P1 - P0).GetSafeNormal(), (P2 - P1).GetSafeNormal(), (P0 - P2).GetSafeNormal() };
				const float LiveLens[3] = { FVector3f::Dist(P0, P1), FVector3f::Dist(P1, P2), FVector3f::Dist(P2, P0) };
				for (int32 p = 0; p < 3; ++p)
				{
					if (Pairs[p][0] == Pairs[p][1]) continue;
					const uint64 EK = MakeEdgeKey(Pairs[p][0], Pairs[p][1]);
					EdgeTriNormals.FindOrAdd(EK).Add(TriN);
					EdgeMidpoint.FindOrAdd(EK) = Mids[p];
					EdgeAxisDir.FindOrAdd(EK) = Dirs[p];
					EdgeLiveLenMap.FindOrAdd(EK, LiveLens[p]);
					if (bAnyDyn)
					{
						DynamicEdges.Add(EK);
						if (bLacksSelfColl) DynamicEdgesLackingSelfCollision.Add(EK);
					}
				}
			}

			FVector WorstFoldPos = FVector::ZeroVector;
			const FVector3f CharUpF32(CharUp);
			for (const auto& EKV : EdgeTriNormals)
			{
				if (!DynamicEdges.Contains(EKV.Key)) continue;
				const auto& Ns = EKV.Value;
				if (Ns.Num() < 2) continue;

				if (bHasLiveVsRestBaseline)
				{
					const float RestDeg = RestEdgeCreaseDegMap.FindRef(EKV.Key);
					if (RestDeg >= 145.0f) continue; // Authored turn-back fold rim

					const FVector3f* MP = EdgeMidpoint.Find(EKV.Key);
					if (MP)
					{
						const FVector MidD(*MP);
						bool bInLoweredAxillaPocket = false;
						for (const FVector& AxPt : LoweredAxillaPocketsCS)
						{
							if (FVector::DistSquared(MidD, AxPt) <= FMath::Square(8.5))
							{
								bInLoweredAxillaPocket = true;
								break;
							}
						}
						if (bInLoweredAxillaPocket) continue;

						// Distinguish natural upright vertical lower-skirt drapery pleats (self-collision enabled, vertical meridian
						// fold axis, upright non-inverted triangle normals, uncollapsed edge length) from horizontal rolled-hem S-curls,
						// self-collision-disabled folds, or crushed triangle gashes!
						if (!DynamicEdgesLackingSelfCollision.Contains(EKV.Key) &&
							FVector::DotProduct(MidD, CharUp) < HipHorizonZ - 4.0)
						{
							const FVector3f EdgeDir = EdgeAxisDir.FindRef(EKV.Key);
							const float RestLen = RestEdgeLenMap.FindRef(EKV.Key);
							const float LiveLen = EdgeLiveLenMap.FindRef(EKV.Key);
							const bool bVerticalMeridianFold = (FMath::Abs(FVector3f::DotProduct(EdgeDir, CharUpF32)) >= 0.68f);
							const bool bUncollapsedEdge = (RestLen <= 1.0e-4f || (LiveLen >= 0.45f * RestLen && LiveLen <= 1.85f * RestLen));
							bool bAllFacesUpright = true;
							for (int32 ni = 0; ni < FMath::Min(Ns.Num(), 4); ++ni)
							{
								if (FMath::Abs(FVector3f::DotProduct(Ns[ni], CharUpF32)) >= 0.50f)
								{
									bAllFacesUpright = false;
									break;
								}
							}
							if (bVerticalMeridianFold && bUncollapsedEdge && bAllFacesUpright)
							{
								continue;
							}
						}
					}
				}

				float WorstEdgeDeg = 0.0f;
				const int32 MaxPair = FMath::Min(Ns.Num(), 16);
				for (int32 a = 0; a < MaxPair; ++a)
				{
					for (int32 b = a + 1; b < MaxPair; ++b)
					{
						const float Dot = FMath::Clamp(FVector3f::DotProduct(Ns[a], Ns[b]), -1.0f, 1.0f);
						WorstEdgeDeg = FMath::Max(WorstEdgeDeg, FMath::RadiansToDegrees(FMath::Acos(Dot)));
					}
				}
				if (bHasLiveVsRestBaseline)
				{
					const float RestDeg = RestEdgeCreaseDegMap.FindRef(EKV.Key);
					if (RestDeg >= 95.0f && WorstEdgeDeg < RestDeg + 25.0f)
					{
						continue;
					}
				}
				if (WorstEdgeDeg > Report.WorstSelfFoldCreaseDeg)
				{
					Report.WorstSelfFoldCreaseDeg = WorstEdgeDeg;
					if (const FVector3f* MP = EdgeMidpoint.Find(EKV.Key)) WorstFoldPos = FVector(*MP);
				}
				if (WorstEdgeDeg >= SafeMaxCreaseDeg)
				{
					++Report.SelfFoldGashEdgeCount;
					if (DynamicEdgesLackingSelfCollision.Contains(EKV.Key))
					{
						++SelfFoldGashEdgesWithoutSelfCollision;
					}
					if (const FVector3f* MP = EdgeMidpoint.Find(EKV.Key))
					{
						FoldDots.Add({ FVector(*MP), FColor(255, 40, 40, 255), 2 });
					}
				}
				else if (WorstEdgeDeg >= 90.0f)
				{
					if (const FVector3f* MP = EdgeMidpoint.Find(EKV.Key))
					{
						FoldDots.Add({ FVector(*MP), FColor(250, 180, 45, 220), 1 });
					}
				}
			}
			if (Report.SelfFoldGashEdgeCount >= 4)
			{
				FClothSolverOffender Off;
				Off.AssetOrSectionName = Report.TargetName;
				Off.IssueType = TEXT("SELF_FOLD_GASH");
				Off.SeverityValue = Report.WorstSelfFoldCreaseDeg;
				Off.LocationCm = WorstFoldPos;
				Off.Detail = FString::Printf(TEXT("%d outer dynamic cloth edges exhibit sharp self-fold gash / rolled-hem curl >= %.0f deg (peak %.1f deg)."),
					Report.SelfFoldGashEdgeCount, SafeMaxCreaseDeg, Report.WorstSelfFoldCreaseDeg);
				Offenders.Add(MoveTemp(Off));
			}
			if (Report.bReflectedChaosConfig && SelfFoldGashEdgesWithoutSelfCollision >= 4 && Report.DynamicVertexCount >= 200)
			{
				FClothSolverOffender Off;
				Off.AssetOrSectionName = Report.TargetName;
				Off.IssueType = TEXT("SELF_COLLISION_DISABLED_ON_FOLDING_CLOTH");
				Off.SeverityValue = static_cast<float>(SelfFoldGashEdgesWithoutSelfCollision);
				Off.LocationCm = WorstFoldPos;
				Off.Detail = FString::Printf(TEXT("%s exhibits %d self-fold gash edges on cloth section(s) with ChaosClothConfig bUseSelfCollisions == false."),
					*Report.TargetName, SelfFoldGashEdgesWithoutSelfCollision);
				Offenders.Add(MoveTemp(Off));
			}
		}

		// 3. Decoupled Sub-Cloth Body-vs-Cloth Tangential Slip Check (measures both skeletal & morph/SBP skin motion >= 1 cm;
		//    subtracts rigid median body displacement so root/pelvis translations never false-fire!)
		if (WeakBodyObj.IsValid() &&
			!WeakBodyObj->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject))
		{
			Report.UnderlyingBodyName = WeakBodyObj->GetName();
			USkinnedMeshComponent* LiveClothComp = WeakClothSkinned.Get();
			if (USkeletalMeshComponent* BodyComp = Cast<USkeletalMeshComponent>(WeakBodyObj.Get()))
			{
				if (USkeletalMesh* BodyMesh = BodyComp->GetSkeletalMeshAsset())
				{
					// Select matched (Rest, Live, Normal) cloth arrays: prefer live FClothSimulData (sim verts),
					// otherwise fall back to live ClothComp render-mesh rest-vs-live vertices so glued LBS/frozen cloth is caught too.
					const TArray<FVector3f>* SlipClothRestPtr = nullptr;
					const TArray<FVector3f>* SlipClothLivePtr = nullptr;
					const TArray<FVector3f>* SlipClothNormPtr = nullptr;
					TArray<FVector3f> FallbackClothRest, FallbackClothLive, FallbackClothNorm;
					TArray<bool> FallbackClothValid;
					bool bHaveLiveClothForSlip = Report.bReadLiveClothSimData &&
						CombinedRestPos.Num() >= 12 &&
						CombinedLivePos.Num() == CombinedRestPos.Num();
					if (bHaveLiveClothForSlip)
					{
						SlipClothRestPtr = &CombinedRestPos;
						SlipClothLivePtr = &CombinedLivePos;
						SlipClothNormPtr = &CombinedNormals;
					}
					else if (LiveClothComp)
					{
						FActualGpuMeshReadbackData ClothLiveData;
						if (ExtractActualWorldGeometryForPrimitive(LiveClothComp, ClothLiveData) &&
							ClothLiveData.bVerticesInRenderOrder &&
							ClothLiveData.WorldPositions.Num() >= 12)
						{
							const FMatrix ClothMat = LiveClothComp->GetComponentTransform().ToMatrixWithScale();
							if (FMath::IsFinite(ClothMat.Determinant()) && FMath::Abs(ClothMat.Determinant()) > 1.0e-12)
							{
								if (const FSkeletalMeshRenderData* ClothRD = ClothSkinnedAsset->GetResourceForRendering();
									ClothRD && ClothRD->LODRenderData.IsValidIndex(ClothLiveData.ActiveLOD))
								{
									const FSkeletalMeshLODRenderData& ClothLodRD = ClothRD->LODRenderData[ClothLiveData.ActiveLOD];
									const FPositionVertexBuffer& ClothRestVB = ClothLodRD.StaticVertexBuffers.PositionVertexBuffer;
									const FStaticMeshVertexBuffer& ClothSMVB = ClothLodRD.StaticVertexBuffers.StaticMeshVertexBuffer;
									const uint32 NumCV = ClothRestVB.GetNumVertices();
									if (NumCV == static_cast<uint32>(ClothLiveData.WorldPositions.Num()) &&
										ClothRestVB.GetVertexData() != nullptr &&
										(!FPlatformProperties::RequiresCookedData() || ClothRestVB.GetAllowCPUAccess()))
									{
										// Restrict render-mesh slip fallback strictly to dynamic outer cloth vertices:
										// 1) Require clothing-enabled render sections (Sec.HasClothingData()) whenever present
										//    so rigid body/armor/hair sections on multi-section characters never pollute slip.
										// 2) When Sec.ClothMappingDataLODs is populated, evaluate exact FMeshToMeshVertData
										//    barycentric mapping against the EXACT cloth LOD referenced by Sec.ClothingData.AssetLodIndex
										//    (matching ClothLiveData.ActiveLOD even when Config.ActiveLOD differs!).
										// 3) Otherwise (coarse sim proxy / unbound test asset), match rest render vertices against
										//    closest sim TRIANGLES from the cloth LOD matching ClothLiveData.ActiveLOD, using a
										//    geometry-scaled normal-loft cone (handling padded/thick/inset-proxy garments while
										//    still excluding off-edge rigid armor, kinematic collars, and back-facing inner linings!).
										struct FLodSimClassification
										{
											const TArray<FVector3f>* RestPos = nullptr;
											TArray<bool> IsDynamic;
											TArray<bool> IsInnerWall;
										};
										TMap<uint64, FLodSimClassification> MismatchedLodSimCache;
										const FVector3f CharUpF32(CharUp);
										auto GetOrBuildLodSimClassification = [&](int32 InRawAssetIdx, const UClothingAssetCommon* InAsset, int32 InClothLodIdx) -> const FLodSimClassification*
										{
											if (!InAsset || !InAsset->LodData.IsValidIndex(InClothLodIdx)) return nullptr;
											const uint64 Key = (static_cast<uint64>(static_cast<uint32>(InRawAssetIdx)) << 32) | static_cast<uint32>(InClothLodIdx);
											if (const FLodSimClassification* Existing = MismatchedLodSimCache.Find(Key)) return Existing;
											const FClothPhysicalMeshData& LodPhys = InAsset->LodData[InClothLodIdx].PhysicalMeshData;
											const int32 NumLodV = LodPhys.Vertices.Num();
											if (NumLodV < 3) return nullptr;
											FLodSimClassification Built;
											Built.RestPos = &LodPhys.Vertices;
											Built.IsDynamic.Init(false, NumLodV);
											const FPointWeightMap* LodMaxDist = LodPhys.FindWeightMap(EWeightMapTargetCommon::MaxDistance);
											for (int32 lv = 0; lv < NumLodV; ++lv)
											{
												const float MD = (LodMaxDist && LodMaxDist->Num() == NumLodV && FMath::IsFinite((*LodMaxDist)[lv])) ? (*LodMaxDist)[lv] : 0.0f;
												Built.IsDynamic[lv] = (MD >= FClothTetherData::KinematicDistanceThreshold);
											}
											TArray<FVector3f> TmpNorms;
											ComputeSimPhysMeshNormalsAndInnerFlags(LodPhys, CharUpF32, TmpNorms, Built.IsInnerWall, nullptr);
											return &MismatchedLodSimCache.Add(Key, MoveTemp(Built));
										};

										const bool bCanReadN = IsStaticMeshTangentsCPUAccessible(ClothSMVB, NumCV);
										TBitArray<> ClothRenderVertMask;
										TBitArray<> ExactMappingKnownMask;
										TBitArray<> ExactMappingDynOuterMask;
										TBitArray<> NonCommonClothFallbackMask;
										TArray<FIntPoint> VertOwnerAssetLod;
										TMap<int32, TArray<int32, TInlineAllocator<2>>> RenderSectionBoundClothLods;
										bool bHasClothRenderSections = false;
										for (const FSkelMeshRenderSection& Sec : ClothLodRD.RenderSections)
										{
											if (!Sec.bDisabled && Sec.HasClothingData() && Sec.NumVertices > 0)
											{
												if (!bHasClothRenderSections)
												{
													ClothRenderVertMask.Init(false, NumCV);
													ExactMappingKnownMask.Init(false, NumCV);
													ExactMappingDynOuterMask.Init(false, NumCV);
													NonCommonClothFallbackMask.Init(false, NumCV);
													VertOwnerAssetLod.Init(FIntPoint(INDEX_NONE, INDEX_NONE), NumCV);
													bHasClothRenderSections = true;
												}
												const uint32 StartV = Sec.BaseVertexIndex;
												const uint32 EndV = FMath::Min(StartV + Sec.NumVertices, NumCV);
												for (uint32 v = StartV; v < EndV; ++v) ClothRenderVertMask[v] = true;

												const int32 RawSecAssetIdx = static_cast<int32>(Sec.CorrespondClothAssetIndex);
												const FCombinedAssetRange* Range = RawAssetToCombinedRange.Find(RawSecAssetIdx);
												const UClothingAssetBase* RawSecAssetBase = MeshClothes.IsValidIndex(RawSecAssetIdx)
													? MeshClothes[RawSecAssetIdx].Get()
													: nullptr;
												const UClothingAssetCommon* SecAsset = Cast<UClothingAssetCommon>(RawSecAssetBase);

												if (SecAsset != nullptr)
												{
													if (Sec.ClothingData.IsValid() && SecAsset->LodData.IsValidIndex(Sec.ClothingData.AssetLodIndex))
													{
														RenderSectionBoundClothLods.FindOrAdd(RawSecAssetIdx).AddUnique(Sec.ClothingData.AssetLodIndex);
														const FIntPoint OwnerTag(RawSecAssetIdx, Sec.ClothingData.AssetLodIndex);
														for (uint32 v = StartV; v < EndV; ++v) VertOwnerAssetLod[v] = OwnerTag;
													}

													if (Sec.ClothingData.IsValid() && Sec.ClothMappingDataLODs.Num() > 0)
													{
														const TArray<FVector3f>* SrcRestPos = nullptr;
														const TArray<bool>* SrcIsDyn = nullptr;
														const TArray<bool>* SrcIsInner = nullptr;
														int32 BaseSV = 0;
														int32 AssetNumSV = 0;
														if (Range && Sec.ClothingData.AssetLodIndex == Range->ClothLodIdx && Range->NumV >= 3)
														{
															SrcRestPos = &CombinedRestPos;
															SrcIsDyn = &CombinedIsDynamic;
															SrcIsInner = &CombinedIsInnerWall;
															BaseSV = Range->BaseV;
															AssetNumSV = Range->NumV;
														}
														else if (const FLodSimClassification* LodClass = GetOrBuildLodSimClassification(RawSecAssetIdx, SecAsset, Sec.ClothingData.AssetLodIndex))
														{
															SrcRestPos = LodClass->RestPos;
															SrcIsDyn = &LodClass->IsDynamic;
															SrcIsInner = &LodClass->IsInnerWall;
															BaseSV = 0;
															AssetNumSV = LodClass->RestPos->Num();
														}

														if (SrcRestPos && SrcIsDyn && SrcIsInner && AssetNumSV >= 3)
														{
															const TArray<FMeshToMeshVertData>& Mapping = Sec.ClothMappingDataLODs[0];
															const uint32 NumMapEntries = static_cast<uint32>(Mapping.Num());
															if (NumMapEntries >= Sec.NumVertices && (NumMapEntries % Sec.NumVertices) == 0)
															{
																const uint32 NumInf = NumMapEntries / Sec.NumVertices;
																for (uint32 LocalV = 0; LocalV < Sec.NumVertices && (StartV + LocalV) < NumCV; ++LocalV)
																{
																	const uint32 GlobalV = StartV + LocalV;
																	FVector3f RestN = FVector3f::ZeroVector;
																	if (bCanReadN)
																	{
																		const FVector4f TZ = ClothSMVB.VertexTangentZ(GlobalV);
																		const FVector3f N(TZ.X, TZ.Y, TZ.Z);
																		if (!N.ContainsNaN() && N.SizeSquared() > 1.0e-6f) RestN = N.GetSafeNormal();
																	}
																	double DynSum = 0.0, InnerSum = 0.0, WSum = 0.0;
																	bool bSawStaticSentinel = false;
																	for (uint32 ci = 0; ci < NumInf; ++ci)
																	{
																		const FMeshToMeshVertData& Entry = Mapping[LocalV * NumInf + ci];
																		const double W = (NumInf > 1)
																			? (FMath::IsFinite(Entry.Weight) ? FMath::Max(static_cast<double>(Entry.Weight), 0.0) : 0.0)
																			: 1.0;
																		// UE 5.9 ClothingMeshUtils.cpp:1165-1190 & SkeletalRenderCPUSkin.cpp:927:
																		// SourceMeshVertIndices[3] == 0xFFFF (FIXED_VERTEX_INDEX) marks static/kinematic verts (or 0-weight unused slots).
																		if (Entry.SourceMeshVertIndices[3] >= 0xFFFF)
																		{
																			bSawStaticSentinel = true;
																			if (W > 1.0e-5) WSum += W;
																			continue;
																		}
																		if (W <= 1.0e-5) continue;
																		if (Entry.PositionBaryCoordsAndDist.ContainsNaN()) continue;
																		const int32 I0 = static_cast<int32>(Entry.SourceMeshVertIndices[0]);
																		const int32 I1 = static_cast<int32>(Entry.SourceMeshVertIndices[1]);
																		const int32 I2 = static_cast<int32>(Entry.SourceMeshVertIndices[2]);
																		if (I0 < 0 || I0 >= AssetNumSV || I1 < 0 || I1 >= AssetNumSV || I2 < 0 || I2 >= AssetNumSV) continue;
																		const int32 G0 = BaseSV + I0, G1 = BaseSV + I1, G2 = BaseSV + I2;
																		if (!SrcIsDyn->IsValidIndex(G0) || !SrcIsDyn->IsValidIndex(G1) || !SrcIsDyn->IsValidIndex(G2)) continue;
																		const double Bx = FMath::Clamp(static_cast<double>(Entry.PositionBaryCoordsAndDist.X), 0.0, 1.0);
																		const double By = FMath::Clamp(static_cast<double>(Entry.PositionBaryCoordsAndDist.Y), 0.0, 1.0);
																		const double Bz = FMath::Clamp(static_cast<double>(Entry.PositionBaryCoordsAndDist.Z), 0.0, 1.0);
																		const double BSum = Bx + By + Bz;
																		if (BSum <= 1.0e-5) continue;
																		const double TriDyn = (Bx * ((*SrcIsDyn)[G0] ? 1.0 : 0.0) +
																			By * ((*SrcIsDyn)[G1] ? 1.0 : 0.0) +
																			Bz * ((*SrcIsDyn)[G2] ? 1.0 : 0.0)) / BSum;
																		// UE 5.9 ClothingMeshUtils.cpp:1182 & SkeletalRenderCPUSkin.cpp:991:
																		// SimBlend encodes smooth transition factor (1 - StaticAlpha); Min avoids double-squaring TriDyn.
																		const double SimBlend = FMath::Clamp(1.0 - static_cast<double>(Entry.SourceMeshVertIndices[3]) / 65535.0, 0.0, 1.0);
																		const double EffDyn = FMath::Min(TriDyn, SimBlend);
																		double TriInner = (Bx * ((*SrcIsInner)[G0] ? 1.0 : 0.0) +
																			By * ((*SrcIsInner)[G1] ? 1.0 : 0.0) +
																			Bz * ((*SrcIsInner)[G2] ? 1.0 : 0.0)) / BSum;
																		// Single-walled outer proxy sim driving double-walled render mesh: reject back-facing inner lining!
																		if (!RestN.IsNearlyZero() &&
																			SrcRestPos->IsValidIndex(G0) && SrcRestPos->IsValidIndex(G1) && SrcRestPos->IsValidIndex(G2))
																		{
																			const FVector3f& SP0 = (*SrcRestPos)[G0];
																			const FVector3f& SP1 = (*SrcRestPos)[G1];
																			const FVector3f& SP2 = (*SrcRestPos)[G2];
																			if (!SP0.ContainsNaN() && !SP1.ContainsNaN() && !SP2.ContainsNaN())
																			{
																				const FVector3f SimFaceN = FVector3f::CrossProduct(SP2 - SP0, SP1 - SP0).GetSafeNormal();
																				if (!SimFaceN.IsNearlyZero() && FVector3f::DotProduct(RestN, SimFaceN) < -0.25f)
																				{
																					TriInner = 1.0;
																				}
																			}
																		}
																		DynSum += W * EffDyn;
																		InnerSum += W * TriInner;
																		WSum += W;
																	}
																	if (WSum > 1.0e-5)
																	{
																		ExactMappingKnownMask[GlobalV] = true;
																		ExactMappingDynOuterMask[GlobalV] = ((DynSum / WSum) >= 0.5 && (InnerSum / WSum) < 0.5);
																	}
																	else if (bSawStaticSentinel)
																	{
																		ExactMappingKnownMask[GlobalV] = true;
																		ExactMappingDynOuterMask[GlobalV] = false;
																	}
																}
															}
														}
													}
												}
												else if (RawSecAssetBase != nullptr)
												{
													// Non-UClothingAssetCommon cloth (e.g., UE 5.9 Dataflow UChaosClothAssetSKMClothingAsset):
													// classify dynamic vs static directly from FMeshToMeshVertData::SourceMeshVertIndices[3]
													// (0xFFFF = static, else SimBlend = 1 - idx3/65535) so non-legacy cloth never loses slip samples!
													bool bClassifiedByMapping = false;
													if (Sec.ClothMappingDataLODs.Num() > 0)
													{
														const TArray<FMeshToMeshVertData>& Mapping = Sec.ClothMappingDataLODs[0];
														const uint32 NumMapEntries = static_cast<uint32>(Mapping.Num());
														if (NumMapEntries >= Sec.NumVertices && (NumMapEntries % Sec.NumVertices) == 0)
														{
															bClassifiedByMapping = true;
															const uint32 NumInf = NumMapEntries / Sec.NumVertices;
															for (uint32 LocalV = 0; LocalV < Sec.NumVertices && (StartV + LocalV) < NumCV; ++LocalV)
															{
																const uint32 GlobalV = StartV + LocalV;
																double DynSum = 0.0, WSum = 0.0;
																bool bSawStaticSentinel = false;
																for (uint32 ci = 0; ci < NumInf; ++ci)
																{
																	const FMeshToMeshVertData& Entry = Mapping[LocalV * NumInf + ci];
																	const double W = (NumInf > 1)
																		? (FMath::IsFinite(Entry.Weight) ? FMath::Max(static_cast<double>(Entry.Weight), 0.0) : 0.0)
																		: 1.0;
																	if (Entry.SourceMeshVertIndices[3] >= 0xFFFF)
																	{
																		bSawStaticSentinel = true;
																		if (W > 1.0e-5) WSum += W;
																		continue;
																	}
																	if (W <= 1.0e-5) continue;
																	const double SimBlend = FMath::Clamp(1.0 - static_cast<double>(Entry.SourceMeshVertIndices[3]) / 65535.0, 0.0, 1.0);
																	DynSum += W * SimBlend;
																	WSum += W;
																}
																if (WSum > 1.0e-5)
																{
																	ExactMappingKnownMask[GlobalV] = true;
																	ExactMappingDynOuterMask[GlobalV] = ((DynSum / WSum) >= 0.5);
																}
																else if (bSawStaticSentinel)
																{
																	ExactMappingKnownMask[GlobalV] = true;
																	ExactMappingDynOuterMask[GlobalV] = false;
																}
																else
																{
																	NonCommonClothFallbackMask[GlobalV] = true;
																}
															}
														}
													}
													if (!bClassifiedByMapping)
													{
														for (uint32 v = StartV; v < EndV; ++v) NonCommonClothFallbackMask[v] = true;
													}
												}
											}
										}

										// Select sim geometry matching ClothLiveData.ActiveLOD for SimTriGrid fallback:
										// collect EVERY unique ClothingData.AssetLodIndex bound by render sections for each asset
										// (so multi-section assets binding distinct cloth LODs never overwrite each other), then fall
										// back to Asset->LodMap honoring INDEX_NONE / out-of-range as cloth-disabled distance LODs!
										auto ResolveRenderClothLods = [&](int32 InRawAssetIdx, const UClothingAssetCommon* InAsset, int32 InMeshLod, TArray<int32, TInlineAllocator<2>>& OutLods)
										{
											OutLods.Reset();
											if (!InAsset || InAsset->LodData.Num() == 0) return;
											if (const TArray<int32, TInlineAllocator<2>>* BoundLods = RenderSectionBoundClothLods.Find(InRawAssetIdx))
											{
												for (const int32 BLod : *BoundLods)
												{
													if (InAsset->LodData.IsValidIndex(BLod)) OutLods.AddUnique(BLod);
												}
												return;
											}
											if (InAsset->LodMap.Num() > 0)
											{
												if (InAsset->LodMap.IsValidIndex(InMeshLod))
												{
													const int32 Mapped = InAsset->LodMap[InMeshLod];
													if (InAsset->LodData.IsValidIndex(Mapped)) OutLods.Add(Mapped);
												}
												return;
											}
											OutLods.Add(FMath::Clamp(InMeshLod, 0, InAsset->LodData.Num() - 1));
										};

										const TArray<FVector3f>* GridSimRestPtr = &CombinedRestPos;
										const TArray<uint32>* GridSimIdxPtr = &CombinedIndices;
										const TArray<FIntPoint>* GridSimTriOwnerPtr = &CombinedTriOwnerAssetLod;
										const TArray<bool>* GridSimDynPtr = &CombinedIsDynamic;
										const TArray<bool>* GridSimInnerPtr = &CombinedIsInnerWall;
										TArray<FVector3f> RenderLodSimRestPos;
										TArray<uint32> RenderLodSimIndices;
										TArray<FIntPoint> RenderLodSimTriOwnerAssetLod;
										TArray<bool> RenderLodSimIsDynamic;
										TArray<bool> RenderLodSimIsInnerWall;
										if (CommonAssets.Num() > 0)
										{
											bool bAnyAssetDiffers = false;
											TArray<int32, TInlineAllocator<2>> TmpLods;
											for (const TPair<int32, UClothingAssetCommon*>& AP : CommonAssets)
											{
												ResolveRenderClothLods(AP.Key, AP.Value, ClothLiveData.ActiveLOD, TmpLods);
												const FCombinedAssetRange* Range = RawAssetToCombinedRange.Find(AP.Key);
												if (TmpLods.Num() != 1 || !Range || Range->ClothLodIdx != TmpLods[0])
												{
													bAnyAssetDiffers = true;
													break;
												}
											}
											if (bAnyAssetDiffers)
											{
												for (const TPair<int32, UClothingAssetCommon*>& AP : CommonAssets)
												{
													const UClothingAssetCommon* Asset = AP.Value;
													ResolveRenderClothLods(AP.Key, Asset, ClothLiveData.ActiveLOD, TmpLods);
													const FCombinedAssetRange* Range = RawAssetToCombinedRange.Find(AP.Key);
													for (const int32 RenderClothLodIdx : TmpLods)
													{
														if (!Asset->LodData.IsValidIndex(RenderClothLodIdx)) continue;
														const FClothPhysicalMeshData& LodPhys = Asset->LodData[RenderClothLodIdx].PhysicalMeshData;
														const int32 NumLodV = LodPhys.Vertices.Num();
														if (NumLodV < 3 || LodPhys.Indices.Num() < 3) continue;
														const int32 BaseOut = RenderLodSimRestPos.Num();
														if (Range && Range->ClothLodIdx == RenderClothLodIdx && Range->NumV == NumLodV)
														{
															for (int32 v = 0; v < NumLodV; ++v)
															{
																RenderLodSimRestPos.Add(CombinedRestPos[Range->BaseV + v]);
																RenderLodSimIsDynamic.Add(CombinedIsDynamic[Range->BaseV + v]);
																RenderLodSimIsInnerWall.Add(CombinedIsInnerWall[Range->BaseV + v]);
															}
														}
														else if (const FLodSimClassification* LodClass = GetOrBuildLodSimClassification(AP.Key, Asset, RenderClothLodIdx))
														{
															for (int32 v = 0; v < NumLodV; ++v)
															{
																RenderLodSimRestPos.Add((*LodClass->RestPos)[v]);
																RenderLodSimIsDynamic.Add(LodClass->IsDynamic[v]);
																RenderLodSimIsInnerWall.Add(LodClass->IsInnerWall[v]);
															}
														}
														else continue;
														const FIntPoint OwnerTag(AP.Key, RenderClothLodIdx);
														for (int32 ti = 0; ti + 2 < LodPhys.Indices.Num(); ti += 3)
														{
															const uint32 i0 = LodPhys.Indices[ti], i1 = LodPhys.Indices[ti + 1], i2 = LodPhys.Indices[ti + 2];
															if (i0 < static_cast<uint32>(NumLodV) && i1 < static_cast<uint32>(NumLodV) && i2 < static_cast<uint32>(NumLodV))
															{
																RenderLodSimIndices.Add(static_cast<uint32>(BaseOut) + i0);
																RenderLodSimIndices.Add(static_cast<uint32>(BaseOut) + i1);
																RenderLodSimIndices.Add(static_cast<uint32>(BaseOut) + i2);
																RenderLodSimTriOwnerAssetLod.Add(OwnerTag);
															}
														}
													}
												}
												// Unconditionally bind RenderLodSim* when LODs differ so a cloth-disabled distance LOD
												// cleanly yields bHasSimTriData = false instead of falling back to LOD 0 Combined*!
												GridSimRestPtr = &RenderLodSimRestPos;
												GridSimIdxPtr = &RenderLodSimIndices;
												GridSimTriOwnerPtr = &RenderLodSimTriOwnerAssetLod;
												GridSimDynPtr = &RenderLodSimIsDynamic;
												GridSimInnerPtr = &RenderLodSimIsInnerWall;
											}
										}

										const TArray<FVector3f>& GridSimRest = *GridSimRestPtr;
										const TArray<uint32>& GridSimIdx = *GridSimIdxPtr;
										const TArray<FIntPoint>& GridSimTriOwner = *GridSimTriOwnerPtr;
										const TArray<bool>& GridSimDyn = *GridSimDynPtr;
										const TArray<bool>& GridSimInner = *GridSimInnerPtr;
										const bool bHasSimTriData = (GridSimRest.Num() >= 3 &&
											GridSimIdx.Num() >= 3 &&
											GridSimDyn.Num() == GridSimRest.Num() &&
											GridSimInner.Num() == GridSimRest.Num());

										if (bHasClothRenderSections || bHasSimTriData)
										{
											FBox SimRestBounds(ForceInit);
											if (bHasSimTriData)
											{
												for (const FVector3f& SP : GridSimRest)
												{
													if (!SP.ContainsNaN() && SP.GetAbsMax() < 1.0e5f) SimRestBounds += FVector(SP);
												}
											}
											// Derive outward normal loft envelope from actual sim mesh span (5..8 cm covers padded/thick/inset-proxy
											// outer garments along +FaceN while rejecting off-edge rigid armor via tighter tangential margin!).
											const double SimSpanCm = SimRestBounds.IsValid ? FMath::Max(SimRestBounds.GetSize().GetMax(), 10.0) : 50.0;
											const double MaxNormalLoftCm = FMath::Clamp(0.10 * SimSpanCm, 5.0, 8.0);
											const double MaxInsetCm = 2.5;
											const double BaseTangentialMarginCm = bHasClothRenderSections ? 3.0 : 2.0;
											const double MaxConeTanCm = BaseTangentialMarginCm + 0.5 * MaxNormalLoftCm;
											const double MaxSearchDistCm = FMath::Sqrt(MaxNormalLoftCm * MaxNormalLoftCm + MaxConeTanCm * MaxConeTanCm);
											const double MaxSearchDistSq = MaxSearchDistCm * MaxSearchDistCm;
											const float SimTriCell = static_cast<float>(MaxSearchDistCm);

											struct FSimRestTri
											{
												FVector A, B, C;
												FVector3f FaceN;
												uint32 I0, I1, I2;
												FIntPoint OwnerAssetLod;
											};
											TArray<FSimRestTri> SimTris;
											TMap<FIntVector, TArray<int32>> SimTriGrid;
											if (bHasSimTriData)
											{
												const int32 NumSimVerts = GridSimRest.Num();
												SimTris.Reserve(GridSimIdx.Num() / 3);
												for (int32 ti = 0; ti + 2 < GridSimIdx.Num(); ti += 3)
												{
													const uint32 i0 = GridSimIdx[ti], i1 = GridSimIdx[ti + 1], i2 = GridSimIdx[ti + 2];
													if (i0 >= static_cast<uint32>(NumSimVerts) || i1 >= static_cast<uint32>(NumSimVerts) || i2 >= static_cast<uint32>(NumSimVerts)) continue;
													const FVector3f& P0 = GridSimRest[i0], &P1 = GridSimRest[i1], &P2 = GridSimRest[i2];
													if (P0.ContainsNaN() || P1.ContainsNaN() || P2.ContainsNaN() ||
														P0.GetAbsMax() >= 1.0e5f || P1.GetAbsMax() >= 1.0e5f || P2.GetAbsMax() >= 1.0e5f) continue;
													const FVector3f FN = FVector3f::CrossProduct(P2 - P0, P1 - P0).GetSafeNormal();
													const int32 TriSeqIdx = ti / 3;
													const FIntPoint OwnerTag = GridSimTriOwner.IsValidIndex(TriSeqIdx) ? GridSimTriOwner[TriSeqIdx] : FIntPoint(INDEX_NONE, INDEX_NONE);
													const int32 TriIdx = SimTris.Add({ FVector(P0), FVector(P1), FVector(P2), FN, i0, i1, i2, OwnerTag });
													const FVector3f BMin(FMath::Min3(P0.X, P1.X, P2.X), FMath::Min3(P0.Y, P1.Y, P2.Y), FMath::Min3(P0.Z, P1.Z, P2.Z));
													const FVector3f BMax(FMath::Max3(P0.X, P1.X, P2.X), FMath::Max3(P0.Y, P1.Y, P2.Y), FMath::Max3(P0.Z, P1.Z, P2.Z));
													const FIntVector CMin = QuantizeCell(BMin, SimTriCell);
													const FIntVector CMax = QuantizeCell(BMax, SimTriCell);
													const int32 MaxCellsPerAxis = 12;
													const int32 X1 = FMath::Min(CMax.X, CMin.X + MaxCellsPerAxis);
													const int32 Y1 = FMath::Min(CMax.Y, CMin.Y + MaxCellsPerAxis);
													const int32 Z1 = FMath::Min(CMax.Z, CMin.Z + MaxCellsPerAxis);
													for (int32 gx = CMin.X; gx <= X1; ++gx)
													{
														for (int32 gy = CMin.Y; gy <= Y1; ++gy)
														{
															for (int32 gz = CMin.Z; gz <= Z1; ++gz)
															{
																SimTriGrid.FindOrAdd(FIntVector(gx, gy, gz)).Add(TriIdx);
															}
														}
													}
												}
											}

											auto EvalTriBary3D = [](const FVector& P, const FVector& A, const FVector& B, const FVector& C, double& OutW0, double& OutW1, double& OutW2)
											{
												const FVector V0 = B - A, V1 = C - A, V2 = P - A;
												const double D00 = FVector::DotProduct(V0, V0);
												const double D01 = FVector::DotProduct(V0, V1);
												const double D11 = FVector::DotProduct(V1, V1);
												const double D20 = FVector::DotProduct(V2, V0);
												const double D21 = FVector::DotProduct(V2, V1);
												const double Denom = D00 * D11 - D01 * D01;
												if (FMath::Abs(Denom) <= 1.0e-10)
												{
													OutW0 = OutW1 = OutW2 = 1.0 / 3.0;
													return;
												}
												const double V = FMath::Clamp((D11 * D20 - D01 * D21) / Denom, 0.0, 1.0);
												const double W = FMath::Clamp((D00 * D21 - D01 * D20) / Denom, 0.0, 1.0);
												const double U = FMath::Clamp(1.0 - V - W, 0.0, 1.0);
												const double Sum = FMath::Max(U + V + W, 1.0e-6);
												OutW0 = U / Sum; OutW1 = V / Sum; OutW2 = W / Sum;
											};

											const FMatrix ClothWorldToCS = ClothMat.Inverse();
											FallbackClothRest.SetNumUninitialized(NumCV);
											FallbackClothLive.SetNumUninitialized(NumCV);
											FallbackClothNorm.Init(FVector3f(0.0f, 1.0f, 0.0f), NumCV);
											FallbackClothValid.Init(false, NumCV);
											const bool bHasCMask = (ClothLiveData.ValidSectionVertexMask.Num() == static_cast<int32>(NumCV));
											int32 ValidFallbackCount = 0;
											for (uint32 cv = 0; cv < NumCV; ++cv)
											{
												if (bHasCMask && !ClothLiveData.ValidSectionVertexMask[cv]) continue;
												if (bHasClothRenderSections && !ClothRenderVertMask[cv]) continue;
												const FVector3f RestP = ClothRestVB.VertexPosition(cv);
												if (RestP.ContainsNaN() || RestP.GetAbsMax() >= 1.0e5f) continue;

												FVector3f RestN = FVector3f::ZeroVector;
												if (bCanReadN)
												{
													const FVector4f TZ = ClothSMVB.VertexTangentZ(cv);
													const FVector3f N(TZ.X, TZ.Y, TZ.Z);
													if (!N.ContainsNaN() && N.SizeSquared() > 1.0e-6f) RestN = N.GetSafeNormal();
												}

												if (bHasClothRenderSections && ExactMappingKnownMask[cv])
												{
													if (!ExactMappingDynOuterMask[cv]) continue;
												}
												else if (bHasClothRenderSections && NonCommonClothFallbackMask[cv])
												{
													// Non-UClothingAssetCommon cloth section (e.g. Dataflow UChaosClothAssetSKMClothingAsset)
													// without readable per-vertex mapping weights: accept clothing-section vertex directly.
												}
												else if (bHasSimTriData && SimTris.Num() > 0)
												{
													const FIntPoint WantAssetLod = (bHasClothRenderSections && VertOwnerAssetLod.IsValidIndex(static_cast<int32>(cv)))
														? VertOwnerAssetLod[static_cast<int32>(cv)]
														: FIntPoint(INDEX_NONE, INDEX_NONE);
													const FVector RestPd(RestP);
													const FIntVector C = QuantizeCell(RestP, SimTriCell);
													int32 BestAlignedTri = INDEX_NONE;
													double BestAlignedD2 = MaxSearchDistSq;
													FVector BestAlignedClosest = FVector::ZeroVector;
													int32 BestAnyTri = INDEX_NONE;
													double BestAnyD2 = MaxSearchDistSq;
													FVector BestAnyClosest = FVector::ZeroVector;
													for (int32 dx = -1; dx <= 1; ++dx)
													{
														for (int32 dy = -1; dy <= 1; ++dy)
														{
															for (int32 dz = -1; dz <= 1; ++dz)
															{
																if (const TArray<int32>* Bucket = SimTriGrid.Find(C + FIntVector(dx, dy, dz)))
																{
																	for (const int32 TriIdx : *Bucket)
																	{
																		const FSimRestTri& Tri = SimTris[TriIdx];
																		if (WantAssetLod.X != INDEX_NONE && Tri.OwnerAssetLod != WantAssetLod) continue;
																		const bool bHasBothN = (!RestN.IsNearlyZero() && !Tri.FaceN.IsNearlyZero());
																		const float NormDot = bHasBothN ? FVector3f::DotProduct(RestN, Tri.FaceN) : 1.0f;
																		// Reject back-facing inner lining against single-walled outer proxy sim!
																		if (NormDot < -0.25f) continue;
																		const FVector CP = FMath::ClosestPointOnTriangleToPoint(RestPd, Tri.A, Tri.B, Tri.C);
																		const FVector Delta = RestPd - CP;
																		const double D2 = Delta.SizeSquared();
																		if (D2 >= BestAnyD2 && D2 >= BestAlignedD2) continue;
																		if (!Tri.FaceN.IsNearlyZero())
																		{
																			const double NormalOff = FVector::DotProduct(Delta, FVector(Tri.FaceN));
																			if (NormalOff < -MaxInsetCm || NormalOff > MaxNormalLoftCm) continue;
																			const double TanSq = FMath::Max(0.0, D2 - NormalOff * NormalOff);
																			const double MaxTan = BaseTangentialMarginCm + 0.5 * FMath::Max(NormalOff, 0.0);
																			if (TanSq > MaxTan * MaxTan) continue;
																		}
																		else if (D2 > BaseTangentialMarginCm * BaseTangentialMarginCm)
																		{
																			continue;
																		}
																		if (D2 < BestAnyD2) { BestAnyD2 = D2; BestAnyTri = TriIdx; BestAnyClosest = CP; }
																		if (NormDot > 0.0f && D2 < BestAlignedD2)
																		{
																			BestAlignedD2 = D2;
																			BestAlignedTri = TriIdx;
																			BestAlignedClosest = CP;
																		}
																	}
																}
															}
														}
													}
													const int32 MatchedTriIdx = (BestAlignedTri != INDEX_NONE) ? BestAlignedTri : BestAnyTri;
													if (MatchedTriIdx == INDEX_NONE) continue;
													const FSimRestTri& MTri = SimTris[MatchedTriIdx];
													const FVector& MClosest = (BestAlignedTri != INDEX_NONE) ? BestAlignedClosest : BestAnyClosest;
													double W0 = 0.0, W1 = 0.0, W2 = 0.0;
													EvalTriBary3D(MClosest, MTri.A, MTri.B, MTri.C, W0, W1, W2);
													const double DynW = W0 * (GridSimDyn[MTri.I0] ? 1.0 : 0.0) +
														W1 * (GridSimDyn[MTri.I1] ? 1.0 : 0.0) +
														W2 * (GridSimDyn[MTri.I2] ? 1.0 : 0.0);
													const double InnerW = W0 * (GridSimInner[MTri.I0] ? 1.0 : 0.0) +
														W1 * (GridSimInner[MTri.I1] ? 1.0 : 0.0) +
														W2 * (GridSimInner[MTri.I2] ? 1.0 : 0.0);
													if (DynW < 0.5 || InnerW >= 0.5) continue;
												}
												else
												{
													// Fail closed: never accept an unclassified render vertex when neither ExactMapping
													// nor SimTriGrid is available (e.g., cloth disabled at this distance LOD or malformed mapping).
													continue;
												}

												FallbackClothRest[cv] = RestP;
												const FVector LP = ClothWorldToCS.TransformPosition(ClothLiveData.WorldPositions[cv]);
												FallbackClothLive[cv] = FVector3f(LP);
												if (!RestN.IsNearlyZero()) FallbackClothNorm[cv] = RestN;
												FallbackClothValid[cv] = true;
												++ValidFallbackCount;
											}
											if (ValidFallbackCount >= 12)
											{
												SlipClothRestPtr = &FallbackClothRest;
												SlipClothLivePtr = &FallbackClothLive;
												SlipClothNormPtr = &FallbackClothNorm;
												bHaveLiveClothForSlip = true;
											}
										}
									}
								}
							}
						}
					}

					// Read body rest & live geometry using exact matrix inverse (non-uniform scale + determinant safe)
					FActualGpuMeshReadbackData BodyLiveData;
					const bool bGotBodyWorld = bHaveLiveClothForSlip && ExtractActualWorldGeometryForPrimitive(BodyComp, BodyLiveData);
					if (bGotBodyWorld && BodyLiveData.bVerticesInRenderOrder && BodyLiveData.WorldPositions.Num() >= 12)
					{
						const FMatrix RefMat = LiveClothComp
							? LiveClothComp->GetComponentTransform().ToMatrixWithScale()
							: BodyComp->GetComponentTransform().ToMatrixWithScale();
						const double RefDet = RefMat.Determinant();
						if (FMath::IsFinite(RefDet) && FMath::Abs(RefDet) > 1.0e-12)
						{
							const FMatrix WorldToClothCS = RefMat.Inverse();
							const FMatrix BodyToClothCS = LiveClothComp
								? (BodyComp->GetComponentTransform().ToMatrixWithScale() * WorldToClothCS)
								: FMatrix::Identity;

							// Extract body rest positions in same order if render data matches
							const FSkeletalMeshRenderData* BodyRD = BodyMesh->GetResourceForRendering();
							if (BodyRD && BodyRD->LODRenderData.IsValidIndex(BodyLiveData.ActiveLOD))
							{
								const FPositionVertexBuffer& BodyRestVB = BodyRD->LODRenderData[BodyLiveData.ActiveLOD].StaticVertexBuffers.PositionVertexBuffer;
								const uint32 NumBodyV = BodyRestVB.GetNumVertices();
								if (NumBodyV == static_cast<uint32>(BodyLiveData.WorldPositions.Num()) &&
									BodyRestVB.GetVertexData() != nullptr &&
									(!FPlatformProperties::RequiresCookedData() || BodyRestVB.GetAllowCPUAccess()))
								{
									constexpr float SlipCell = 4.0f;
									TMap<FIntVector, TArray<int32>> BodyRestGrid;
									TArray<FVector3f> BodyRestInClothCS;
									TArray<FVector3f> BodyLiveInClothCS;
									BodyRestInClothCS.SetNumUninitialized(NumBodyV);
									BodyLiveInClothCS.SetNumUninitialized(NumBodyV);
									const bool bHasBMask = (BodyLiveData.ValidSectionVertexMask.Num() == static_cast<int32>(NumBodyV));
									for (uint32 bv = 0; bv < NumBodyV; ++bv)
									{
										if (bHasBMask && !BodyLiveData.ValidSectionVertexMask[bv])
										{
											BodyRestInClothCS[bv] = FVector3f::ZeroVector;
											BodyLiveInClothCS[bv] = FVector3f::ZeroVector;
											continue;
										}
										const FVector RPv = BodyToClothCS.TransformPosition(FVector(BodyRestVB.VertexPosition(bv)));
										const FVector LPv = WorldToClothCS.TransformPosition(BodyLiveData.WorldPositions[bv]);
										const FVector3f RP(RPv);
										const FVector3f LP(LPv);
										BodyRestInClothCS[bv] = RP;
										BodyLiveInClothCS[bv] = LP;
										if (!RP.ContainsNaN() && RP.GetAbsMax() < 1.0e5f)
										{
											BodyRestGrid.FindOrAdd(QuantizeCell(RP, SlipCell)).Add(static_cast<int32>(bv));
										}
									}

									const TArray<FVector3f>& SlipRest = *SlipClothRestPtr;
									const TArray<FVector3f>& SlipLive = *SlipClothLivePtr;
									const TArray<FVector3f>& SlipNorm = *SlipClothNormPtr;
									const bool bUseSimMasks = (SlipClothRestPtr == &CombinedRestPos);

									struct FSlipSample
									{
										FVector3f BodyDisp;
										FVector3f ClothDisp;
										FVector3f Norm;
									};
									TArray<FSlipSample> Samples;
									Samples.Reserve(SlipRest.Num() / 2);
									FVector RigidBodyDispSum = FVector::ZeroVector;
									for (int32 cv = 0; cv < SlipRest.Num(); ++cv)
									{
										if (bUseSimMasks && (!CombinedIsDynamic[cv] || CombinedIsInnerWall[cv])) continue;
										if (!bUseSimMasks && FallbackClothValid.IsValidIndex(cv) && !FallbackClothValid[cv]) continue;
										const FVector3f& CRest = SlipRest[cv];
										const FVector3f& CLive = SlipLive[cv];
										const FVector3f& CNorm = SlipNorm[cv];
										if (CRest.ContainsNaN() || CLive.ContainsNaN() || CNorm.IsNearlyZero()) continue;
										const FIntVector C = QuantizeCell(CRest, SlipCell);
										int32 BestBV = INDEX_NONE;
										float BestD2 = 3.5f * 3.5f; // within 3.5 cm of underlying body surface
										for (int32 dx = -1; dx <= 1; ++dx)
										{
											for (int32 dy = -1; dy <= 1; ++dy)
											{
												for (int32 dz = -1; dz <= 1; ++dz)
												{
													if (const TArray<int32>* Bucket = BodyRestGrid.Find(C + FIntVector(dx, dy, dz)))
													{
														for (const int32 bv : *Bucket)
														{
															const float D2 = FVector3f::DistSquared(CRest, BodyRestInClothCS[bv]);
															if (D2 < BestD2) { BestD2 = D2; BestBV = bv; }
														}
													}
												}
											}
										}
										if (BestBV == INDEX_NONE) continue;
										const FVector3f BodyDisp = BodyLiveInClothCS[BestBV] - BodyRestInClothCS[BestBV];
										const FVector3f ClothDisp = CLive - CRest;
										if (BodyDisp.ContainsNaN() || ClothDisp.ContainsNaN()) continue;
										RigidBodyDispSum += FVector(BodyDisp);
										Samples.Add({ BodyDisp, ClothDisp, CNorm });
									}

									const FVector3f RigidShift = (Samples.Num() > 0)
										? FVector3f(RigidBodyDispSum / static_cast<double>(Samples.Num()))
										: FVector3f::ZeroVector;
									TArray<float> BodyTanDisps;
									TArray<float> RelTanSlips;
									for (const FSlipSample& S : Samples)
									{
										// Subtract rigid centroid body translation so locomotion root/pelvis shift is invariant!
										const FVector3f RelBodyDisp = S.BodyDisp - RigidShift;
										const FVector3f RelClothDisp = S.ClothDisp - RigidShift;
										const FVector3f BodyTan = RelBodyDisp - S.Norm * FVector3f::DotProduct(RelBodyDisp, S.Norm);
										const float BodyTanMag = BodyTan.Size();
										if (BodyTanMag < 1.0f) continue; // local non-rigid skin deformation must be >= 1 cm tangentially
										const FVector3f ClothTan = RelClothDisp - S.Norm * FVector3f::DotProduct(RelClothDisp, S.Norm);
										const float RelSlipMag = (ClothTan - BodyTan).Size();
										BodyTanDisps.Add(BodyTanMag);
										RelTanSlips.Add(RelSlipMag / BodyTanMag);
									}

									if (BodyTanDisps.Num() >= 12)
									{
										BodyTanDisps.Sort();
										RelTanSlips.Sort();
										Report.bMeasuredSubClothSlip = true;
										Report.MedianBodyTangentialDispCm = BodyTanDisps[BodyTanDisps.Num() / 2];
										Report.SubClothTangentialSlipRatio = RelTanSlips[RelTanSlips.Num() / 2];
										if (Report.SubClothTangentialSlipRatio < FMath::Max(Config.MinExpectedSubClothSlipRatio, 0.01f))
										{
											FClothSolverOffender Off;
											Off.AssetOrSectionName = Report.TargetName;
											Off.IssueType = TEXT("SUBCLOTH_SLIP_GLUED");
											Off.SeverityValue = Report.SubClothTangentialSlipRatio;
											Off.Detail = FString::Printf(TEXT("Dynamic cloth is glued 1:1 to moving body (median tangential slip ratio %.2f < %.2f across %.1f cm local skin motion)."),
												Report.SubClothTangentialSlipRatio, Config.MinExpectedSubClothSlipRatio, Report.MedianBodyTangentialDispCm);
											Offenders.Add(MoveTemp(Off));
										}
									}
								}
							}
						}
					}
				}
			}
		}

		// 4. Stride-Coplanar Inter-Thigh Vacuum/Suction Check (attenuates cleanly with live sagittal thigh split
		//    and verifies a continuous anterior/posterior skirt bridge spans X=0 so pants/shorts never false-fire!)
		TArray<FVector2D> SliceClothPts;
		TArray<FVector2D> SliceSuctionPts;
		FVector2D SliceThighL = FVector2D::ZeroVector;
		FVector2D SliceThighR = FVector2D::ZeroVector;
		bool bHasSliceThighs = false;

		if (ThighLIdx != INDEX_NONE && ThighRIdx != INDEX_NONE && NumEvalV >= 12)
		{
			// Track pelvis rotation delta into EvalPoseCS so stride/turn animations slice along the posed body frame
			FVector SuctionUp = CharUp;
			FVector SuctionLeft = CharLeft;
			FVector SuctionFwd = CharFwd;
			if (bPoseDiffersFromRef && PelvisIdx != INDEX_NONE && RefCS.IsValidIndex(PelvisIdx) && EvalPoseCS.IsValidIndex(PelvisIdx))
			{
				const FQuat PelvisDeltaRot = EvalPoseCS[PelvisIdx].GetRotation() * RefCS[PelvisIdx].GetRotation().Inverse();
				if (!PelvisDeltaRot.ContainsNaN())
				{
					const FVector RUp = PelvisDeltaRot.RotateVector(CharUp);
					const FVector RLeft = PelvisDeltaRot.RotateVector(CharLeft);
					const FVector RFwd = PelvisDeltaRot.RotateVector(CharFwd);
					if (RUp.SizeSquared() > 0.5 && RLeft.SizeSquared() > 0.5 && RFwd.SizeSquared() > 0.5)
					{
						SuctionUp = RUp.GetSafeNormal();
						SuctionLeft = RLeft.GetSafeNormal();
						SuctionFwd = RFwd.GetSafeNormal();
					}
				}
			}

			const FVector HipL = EvalPoseCS[ThighLIdx].GetLocation();
			const FVector HipR = EvalPoseCS[ThighRIdx].GetLocation();
			const FVector KneeL = (CalfLIdx != INDEX_NONE) ? EvalPoseCS[CalfLIdx].GetLocation() : (HipL - SuctionUp * 40.0);
			const FVector KneeR = (CalfRIdx != INDEX_NONE) ? EvalPoseCS[CalfRIdx].GetLocation() : (HipR - SuctionUp * 40.0);
			const FVector MidThighL = 0.5 * (HipL + KneeL);
			const FVector MidThighR = 0.5 * (HipR + KneeR);

			const double ThighSpanL = FMath::Abs(FVector::DotProduct(HipL - KneeL, SuctionUp));
			const double ThighSpanR = FMath::Abs(FVector::DotProduct(HipR - KneeR, SuctionUp));
			const double MinThighZ = FMath::Max(FVector::DotProduct(KneeL, SuctionUp), FVector::DotProduct(KneeR, SuctionUp)) + 4.0;
			const double MaxThighZ = FMath::Min(FVector::DotProduct(HipL, SuctionUp), FVector::DotProduct(HipR, SuctionUp)) - 4.0;

			if (MaxThighZ > MinThighZ + 6.0 && ThighSpanL > 10.0 && ThighSpanR > 10.0)
			{
				const double SagittalSplitCm = FMath::Abs(FVector::DotProduct(MidThighL - MidThighR, SuctionFwd));
				Report.LiveSagittalThighSplitCm = static_cast<float>(SagittalSplitCm);
				// Scale allowable bridge concavity proportionally with live sagittal thigh split so wide single-leg strides never false-fire!
				const double AllowedSuctionMm = static_cast<double>(FMath::Max(Config.MaxAllowedInterThighSuctionMm, 5.0f)) + SagittalSplitCm * 3.0;
				Report.AllowedInterThighSuctionMm = static_cast<float>(AllowedSuctionMm);

				const FVector MidOrigin = 0.5 * (MidThighL + MidThighR);
				const double SliceZ = 0.5 * (MinThighZ + MaxThighZ);
				SliceThighL = FVector2D(FVector::DotProduct(MidThighL - MidOrigin, SuctionLeft), FVector::DotProduct(MidThighL - MidOrigin, SuctionFwd));
				SliceThighR = FVector2D(FVector::DotProduct(MidThighR - MidOrigin, SuctionLeft), FVector::DotProduct(MidThighR - MidOrigin, SuctionFwd));
				bHasSliceThighs = true;

				const double LatMin = FMath::Min(SliceThighL.X, SliceThighR.X) + 1.5;
				const double LatMax = FMath::Max(SliceThighL.X, SliceThighR.X) - 1.5;
				if (LatMax > LatMin + 2.0)
				{
					// Slice thigh band into 5 horizontal slabs and compare inter-thigh cloth against the thigh-coplanar anterior/posterior chord!
					constexpr int32 NumSlabs = 5;
					const double SlabH = (MaxThighZ - MinThighZ) / static_cast<double>(NumSlabs);
					FVector WorstSuctionPos = MidOrigin;

					// Pre-check which slabs have a continuous anterior/posterior skirt bridge across the inter-thigh midline
					// (supports BOTH straddling triangles AND symmetric center-seam skirts meeting at X = MidX, while
					// rejecting two-tube pants/shorts whose separate leg tubes stay away from MidX or face laterally!).
					TArray<bool> bSlabLeftBridge, bSlabRightBridge;
					bSlabLeftBridge.Init(false, NumSlabs);
					bSlabRightBridge.Init(false, NumSlabs);
					const double GlobalMidX = 0.5 * (SliceThighL.X + SliceThighR.X);
					for (int32 i = 0; i + 2 < EvalIdx.Num(); i += 3)
					{
						const uint32 i0 = EvalIdx[i], i1 = EvalIdx[i + 1], i2 = EvalIdx[i + 2];
						if (i0 >= static_cast<uint32>(NumEvalV) || i1 >= static_cast<uint32>(NumEvalV) || i2 >= static_cast<uint32>(NumEvalV)) continue;
						if (bUseEvalSimMasks && (CombinedIsInnerWall[i0] || CombinedIsInnerWall[i1] || CombinedIsInnerWall[i2])) continue;
						const FVector P0(EvalPos[i0]), P1(EvalPos[i1]), P2(EvalPos[i2]);
						if (P0.ContainsNaN() || P1.ContainsNaN() || P2.ContainsNaN()) continue;
						const double Zc = FVector::DotProduct((P0 + P1 + P2) / 3.0, SuctionUp);
						if (Zc < MinThighZ || Zc > MaxThighZ) continue;
						const FVector TriN = FVector::CrossProduct(P2 - P0, P1 - P0).GetSafeNormal();
						if (TriN.IsNearlyZero() || FMath::Abs(FVector::DotProduct(TriN, SuctionFwd)) <= 0.40) continue;

						const double x0 = FVector::DotProduct(P0 - MidOrigin, SuctionLeft);
						const double x1 = FVector::DotProduct(P1 - MidOrigin, SuctionLeft);
						const double x2 = FVector::DotProduct(P2 - MidOrigin, SuctionLeft);
						const double TriMinX = FMath::Min3(x0, x1, x2);
						const double TriMaxX = FMath::Max3(x0, x1, x2);
						const int32 SIdx = FMath::Clamp(FMath::FloorToInt((Zc - MinThighZ) / SlabH), 0, NumSlabs - 1);
						// Triangle reaches MidX from the +X (Left) side or crosses MidX
						if (TriMinX <= GlobalMidX + 0.5 && TriMaxX > GlobalMidX + 0.25)
						{
							bSlabLeftBridge[SIdx] = true;
						}
						// Triangle reaches MidX from the -X (Right) side or crosses MidX
						if (TriMaxX >= GlobalMidX - 0.5 && TriMinX < GlobalMidX - 0.25)
						{
							bSlabRightBridge[SIdx] = true;
						}
					}

					for (int32 s = 0; s < NumSlabs; ++s)
					{
						if (!bSlabLeftBridge[s] || !bSlabRightBridge[s]) continue;
						const double ZLo = MinThighZ + static_cast<double>(s) * SlabH;
						const double ZHi = ZLo + SlabH;
						const double ZMid = 0.5 * (ZLo + ZHi);
						const double FracL = FMath::Clamp((FVector::DotProduct(HipL, SuctionUp) - ZMid) / FMath::Max(FVector::DotProduct(HipL - KneeL, SuctionUp), 1.0), 0.0, 1.0);
						const double FracR = FMath::Clamp((FVector::DotProduct(HipR, SuctionUp) - ZMid) / FMath::Max(FVector::DotProduct(HipR - KneeR, SuctionUp), 1.0), 0.0, 1.0);
						const FVector AxisL = FMath::Lerp(HipL, KneeL, FracL);
						const FVector AxisR = FMath::Lerp(HipR, KneeR, FracR);
						const double XL = FVector::DotProduct(AxisL - MidOrigin, SuctionLeft);
						const double XR = FVector::DotProduct(AxisR - MidOrigin, SuctionLeft);
						if (FMath::Abs(XL - XR) < 4.0) continue;

						// Measure anterior & posterior cloth envelope over Left thigh and Right thigh in this slab
						double FrontL = -DBL_MAX, FrontR = -DBL_MAX;
						double BackL = DBL_MAX, BackR = DBL_MAX;
						TArray<int32> SlabVerts;
						for (int32 v = 0; v < NumEvalV; ++v)
						{
							if (bUseEvalSimMasks && CombinedIsInnerWall[v]) continue;
							const FVector P(EvalPos[v]);
							if (P.ContainsNaN()) continue;
							const double Z = FVector::DotProduct(P, SuctionUp);
							if (Z < ZLo || Z > ZHi) continue;
							SlabVerts.Add(v);
							const double X = FVector::DotProduct(P - MidOrigin, SuctionLeft);
							const double Y = FVector::DotProduct(P - MidOrigin, SuctionFwd);
							if (FMath::Abs(Z - SliceZ) <= SlabH * 0.65)
							{
								SliceClothPts.Add(FVector2D(X, Y));
							}
							if (FMath::Abs(X - XL) <= 4.5)
							{
								FrontL = FMath::Max(FrontL, Y);
								BackL = FMath::Min(BackL, Y);
							}
							if (FMath::Abs(X - XR) <= 4.5)
							{
								FrontR = FMath::Max(FrontR, Y);
								BackR = FMath::Min(BackR, Y);
							}
						}
						if (FrontL == -DBL_MAX || FrontR == -DBL_MAX || BackL == DBL_MAX || BackR == DBL_MAX) continue;
						Report.bMeasuredInterThighSuction = true;

						// Check vertices inside the inter-thigh corridor (strictly between thigh axes)
						const double CorridorLo = FMath::Min(XL, XR) + 2.0;
						const double CorridorHi = FMath::Max(XL, XR) - 2.0;
						const double AxisFrontY_R = FVector::DotProduct(AxisR - MidOrigin, SuctionFwd);
						const double AxisFrontY_L = FVector::DotProduct(AxisL - MidOrigin, SuctionFwd);
						for (const int32 v : SlabVerts)
						{
							const FVector P(EvalPos[v]);
							const double X = FVector::DotProduct(P - MidOrigin, SuctionLeft);
							if (X <= CorridorLo || X >= CorridorHi) continue;
							const double T = (X - XR) / (XL - XR);
							const double ChordFrontY = FMath::Lerp(FrontR, FrontL, T);
							const double ChordBackY = FMath::Lerp(BackR, BackL, T);
							const double MidChordY = 0.5 * (ChordFrontY + ChordBackY);
							const double Y = FVector::DotProduct(P - MidOrigin, SuctionFwd);
							const double Z = FVector::DotProduct(P, SuctionUp);

							// During walking strides, smoothly attenuate diagonal stride-curtain chords sitting in front of / behind
							// the thigh-bone axis chord scaled by local thigh anterior/posterior radius (zero discontinuous cliff).
							const double AxisBoneChordY = FMath::Lerp(AxisFrontY_R, AxisFrontY_L, T);
							const double LocalAntRadCm = FMath::Lerp(FMath::Max(FrontR - AxisFrontY_R, 1.0), FMath::Max(FrontL - AxisFrontY_L, 1.0), T);
							const double LocalPostRadCm = FMath::Lerp(FMath::Max(AxisFrontY_R - BackR, 1.0), FMath::Max(AxisFrontY_L - BackL, 1.0), T);
							const double StrideBridgeAlpha = FMath::SmoothStep(6.0, 14.0, SagittalSplitCm);
							double SuctionMm = 0.0;
							if (Y >= MidChordY)
							{
								const double CurtainAlpha = StrideBridgeAlpha *
									FMath::SmoothStep(0.30 * LocalAntRadCm, 0.70 * LocalAntRadCm, Y - AxisBoneChordY);
								SuctionMm = FMath::Max(ChordFrontY - Y, 0.0) * 10.0 * (1.0 - CurtainAlpha);
							}
							else
							{
								const double CurtainAlpha = StrideBridgeAlpha *
									FMath::SmoothStep(0.30 * LocalPostRadCm, 0.70 * LocalPostRadCm, AxisBoneChordY - Y);
								SuctionMm = FMath::Max(Y - ChordBackY, 0.0) * 10.0 * (1.0 - CurtainAlpha);
							}
							if (SuctionMm > Report.WorstInterThighSuctionMm)
							{
								Report.WorstInterThighSuctionMm = static_cast<float>(SuctionMm);
								WorstSuctionPos = P;
							}
							if (SuctionMm > AllowedSuctionMm)
							{
								++Report.InterThighSuctionVertCount;
								if (FMath::Abs(Z - SliceZ) <= SlabH * 0.65)
								{
									SliceSuctionPts.Add(FVector2D(X, Y));
								}
							}
						}
					}

					if (Report.InterThighSuctionVertCount >= 3 && Report.WorstInterThighSuctionMm > Report.AllowedInterThighSuctionMm)
					{
						FClothSolverOffender Off;
						Off.AssetOrSectionName = Report.TargetName;
						Off.IssueType = TEXT("INTER_THIGH_SUCTION");
						Off.BoneName = TEXT("thigh_l/thigh_r");
						Off.SeverityValue = Report.WorstInterThighSuctionMm;
						Off.LocationCm = WorstSuctionPos;
						Off.Detail = FString::Printf(TEXT("%d skirt/garment vertices vacuum-sucked %.1f mm between thighs (stride-adjusted limit %.1f mm at %.1f cm thigh split)."),
							Report.InterThighSuctionVertCount, Report.WorstInterThighSuctionMm, Report.AllowedInterThighSuctionMm, Report.LiveSagittalThighSplitCm);
						Offenders.Add(MoveTemp(Off));
					}
				}
			}
		}

		// 5. Sort TopOffenders & assemble FailureCodes
		Offenders.Sort([](const FClothSolverOffender& A, const FClothSolverOffender& B)
		{
			return A.SeverityValue > B.SeverityValue;
		});
		if (Offenders.Num() > 12) Offenders.SetNum(12);
		Report.TopOffenders = MoveTemp(Offenders);

		if (Report.CausticMappingVertexCount > 0)
		{
			Report.FailureCodes.AddUnique(TEXT("CLOTH_CAUSTIC_MESH_TO_MESH_BARYCENTRICS"));
		}
		if (Report.InvertedMappingNormalVertexCount > 0)
		{
			Report.FailureCodes.AddUnique(TEXT("CLOTH_MAPPING_INVERTED_SIM_NORMAL_SIGN"));
		}
		if (Report.PostBindDriftVertexCount >= 4)
		{
			Report.FailureCodes.AddUnique(TEXT("CLOTH_POST_BIND_REST_TO_PROXY_DRIFT"));
		}
		if (Report.UnweldedSeamTearPairCount > 0)
		{
			Report.FailureCodes.AddUnique(TEXT("CLOTH_MAPPING_UNWELDED_SEAM_TEAR_RISK"));
		}
		if (Report.IsolatedStaticPinVertexCount > 0)
		{
			Report.FailureCodes.AddUnique(TEXT("CLOTH_MAPPING_ISOLATED_STATIC_PIN_PUCKER"));
		}
		if (Report.AbruptKinematicCliffEdgeCount >= 16)
		{
			Report.FailureCodes.AddUnique(TEXT("CLOTH_MAPPING_ABRUPT_KINEMATIC_TRANSITION_CLIFF"));
		}
		if (Report.bHiddenComponentSimulatingLeak)
		{
			Report.FailureCodes.AddUnique(TEXT("CLOTH_HIDDEN_COMPONENT_SIMULATING_LEAK"));
		}
		if (Report.DynamicVertexCount > 6000 && Report.SimToRenderVertexRatio > 0.85f)
		{
			Report.FailureCodes.AddUnique(TEXT("CLOTH_UNPROXIED_HIGH_POLY_SIM_MESH"));
		}
		if (Report.ExpStiffnessDeadZoneConstraintCount > 0)
		{
			Report.FailureCodes.AddUnique(TEXT("CLOTH_EXP_STIFFNESS_DEAD_ZONE"));
		}
		if (Report.SwayContaminatedBoneWeightVertCount >= 4)
		{
			Report.FailureCodes.AddUnique(TEXT("CLOTH_ANIM_DRIVE_BONE_SWAY_CONTAMINATION"));
		}
		if (Report.bReflectedChaosConfig && SelfFoldGashEdgesWithoutSelfCollision >= 4 && Report.DynamicVertexCount >= 200)
		{
			Report.FailureCodes.AddUnique(TEXT("CLOTH_SELF_COLLISION_DISABLED_ON_FREE_SKIRT"));
		}
		if (bAnyAssetFailedLimbTether || (Report.AuditedTorsoSkirtTetherCount > 0 && Report.LimbAnchoredTetherRatio > SafeMaxLimbTetherRatio))
		{
			Report.FailureCodes.AddUnique(TEXT("CLOTH_TETHER_ANCHORED_TO_LIMB"));
		}
		if (bAnyAssetFailedPinDesync || (Report.PairedDoubleWallVertCount >= 16 && Report.DoubleWallPinDesyncRatio > SafeMaxDesyncRatio))
		{
			Report.FailureCodes.AddUnique(TEXT("CLOTH_DOUBLE_WALL_PIN_DESYNC"));
		}
		if (bFlaggedZeroSlackConfig)
		{
			Report.FailureCodes.AddUnique(TEXT("CLOTH_ZERO_SLACK_OVER_DYNAMIC_TISSUE"));
		}
		if (Report.SelfFoldGashEdgeCount >= 4)
		{
			Report.FailureCodes.AddUnique(TEXT("CLOTH_SELF_FOLD_GASH_OR_HEM_CURL"));
		}
		if (Report.bMeasuredSubClothSlip && Report.SubClothTangentialSlipRatio < FMath::Max(Config.MinExpectedSubClothSlipRatio, 0.01f))
		{
			Report.FailureCodes.AddUnique(TEXT("CLOTH_SUBCLOTH_SLIP_GLUED"));
		}
		// 5b. UE 5.9 AddClothCollisionSource External-Collider Zero-Substep-Interpolation & Runtime Skin-Overshoot Audit
		if (USkeletalMeshComponent* ExtClothComp = WeakClothComp.Get(); IsValid(ExtClothComp))
		{
			const TArray<FClothCollisionSource>& ExtSources = ExtClothComp->GetClothCollisionSources();
			FActualGpuMeshReadbackData BodySkinForExtAudit;
			bool bHasBodySkinForExtAudit = false;
			TMap<FIntVector, TArray<int32, TInlineAllocator<8>>> ExtSkinGrid;
			constexpr double ExtSkinCellCm = 3.0;
			if (UPrimitiveComponent* BodyPrimForExt = Cast<UPrimitiveComponent>(WeakBodyObj.Get()); IsValid(BodyPrimForExt))
			{
				bHasBodySkinForExtAudit = ExtractActualWorldGeometryForPrimitive(BodyPrimForExt, BodySkinForExtAudit) &&
					BodySkinForExtAudit.WorldPositions.Num() >= 16;
				if (bHasBodySkinForExtAudit)
				{
					for (int32 sv = 0; sv < BodySkinForExtAudit.WorldPositions.Num(); ++sv)
					{
						if (BodySkinForExtAudit.ValidSectionVertexMask.IsValidIndex(sv) && !BodySkinForExtAudit.ValidSectionVertexMask[sv]) continue;
						const FVector& SP = BodySkinForExtAudit.WorldPositions[sv];
						if (SP.ContainsNaN()) continue;
						ExtSkinGrid.FindOrAdd(FIntVector(
							FMath::FloorToInt(SP.X / ExtSkinCellCm),
							FMath::FloorToInt(SP.Y / ExtSkinCellCm),
							FMath::FloorToInt(SP.Z / ExtSkinCellCm))).Add(sv);
					}
				}
			}
			for (const FClothCollisionSource& Src : ExtSources)
			{
				USkeletalMeshComponent* SrcSkel = Src.SourceComponent.Get();
				UPhysicsAsset* SrcPA = Src.SourcePhysicsAsset.Get();
				if (!IsValid(SrcSkel) || !IsValid(SrcPA)) continue;
				++Report.ExternalCollisionSourceCount;
				for (const TObjectPtr<USkeletalBodySetup>& BodySetupPtr : SrcPA->SkeletalBodySetups)
				{
					const USkeletalBodySetup* BS = BodySetupPtr.Get();
					if (!IsValid(BS)) continue;
					const int32 NumSpheres = BS->AggGeom.SphereElems.Num();
					const int32 NumSphyls = BS->AggGeom.SphylElems.Num();
					const int32 NumTapered = BS->AggGeom.TaperedCapsuleElems.Num();
					const int32 PrimCount = NumSpheres + NumSphyls + NumTapered;
					if (PrimCount == 0) continue;
					Report.ExternalCollisionPrimitiveCount += PrimCount;

					const FString BoneLow = BS->BoneName.ToString().ToLower();
					const bool bIsDynamicMovingBone =
						!BoneLow.Equals(TEXT("root")) &&
						!BoneLow.Contains(TEXT("armor")) &&
						(BoneLow.Contains(TEXT("thigh")) || BoneLow.Contains(TEXT("calf")) || BoneLow.Contains(TEXT("foot")) ||
						 BoneLow.Contains(TEXT("knee")) || BoneLow.Contains(TEXT("shin")) || BoneLow.Contains(TEXT("upleg")) ||
						 BoneLow.Contains(TEXT("leg")) || BoneLow.Contains(TEXT("hips")) || BoneLow.Contains(TEXT("breast")) ||
						 BoneLow.Contains(TEXT("pp_")) || BoneLow.Contains(TEXT("pectoral")) || BoneLow.Contains(TEXT("clavicle")) ||
						 BoneLow.Contains(TEXT("shoulder")) || BoneLow.Contains(TEXT("chest")) || BoneLow.Contains(TEXT("spine")) ||
						 BoneLow.Contains(TEXT("pelvis")) || BoneLow.Contains(TEXT("arm")) || BoneLow.Contains(TEXT("hand")));
					if (bIsDynamicMovingBone)
					{
						Report.ExternalDynamicBoneCollisionCount += PrimCount;
					}

					const int32 BoneIdx = SrcSkel->GetBoneIndex(BS->BoneName);
					FTransform BoneWorldXf;
					if (bHasBodySkinForExtAudit && BoneIdx != INDEX_NONE &&
						TryGetValidBoneWorldTransform(SrcSkel, BoneIdx, BoneWorldXf, /*bAllowRefPoseFallback=*/true))
					{
						const double UniformScale = FMath::Max(static_cast<double>(BoneWorldXf.GetScale3D().GetAbsMax()), 1.0e-3);
						auto EvalExternalSurfacePt = [&](const FVector& SurfPtW, const FVector& OutDirRaw)
						{
							const FVector OutDir = OutDirRaw.GetSafeNormal();
							if (OutDir.IsNearlyZero() || SurfPtW.ContainsNaN()) return;
							const FIntVector C(
								FMath::FloorToInt(SurfPtW.X / ExtSkinCellCm),
								FMath::FloorToInt(SurfPtW.Y / ExtSkinCellCm),
								FMath::FloorToInt(SurfPtW.Z / ExtSkinCellCm));
							double BestDistSq = 1.0e18;
							FVector NearestSkin = SurfPtW;
							for (int32 rRad = 1; rRad <= 4 && BestDistSq > 1.0e16; rRad *= 2)
							{
								for (int32 dz = -rRad; dz <= rRad; ++dz)
									for (int32 dy = -rRad; dy <= rRad; ++dy)
										for (int32 dx = -rRad; dx <= rRad; ++dx)
											if (const auto* Bkt = ExtSkinGrid.Find(C + FIntVector(dx, dy, dz)))
												for (int32 sv : *Bkt)
												{
													const FVector& SP = BodySkinForExtAudit.WorldPositions[sv];
													const double D2 = FVector::DistSquared(SurfPtW, SP);
													if (D2 < BestDistSq) { BestDistSq = D2; NearestSkin = SP; }
												}
							}
							if (BestDistSq < 1.0e16)
							{
								const double SignedOvershootCm = FVector::DotProduct(SurfPtW - NearestSkin, OutDir);
								const float OvershootMm = static_cast<float>(SignedOvershootCm * 10.0);
								if (OvershootMm > Report.WorstExternalColliderSkinOvershootMm)
								{
									Report.WorstExternalColliderSkinOvershootMm = OvershootMm;
									Report.WorstExternalColliderBoneName = BS->BoneName.ToString();
								}
							}
						};

						static const FVector SphereDirs[6] = {
							FVector(1,0,0), FVector(-1,0,0), FVector(0,1,0), FVector(0,-1,0), FVector(0,0,1), FVector(0,0,-1)
						};
						for (const FKSphereElem& Sph : BS->AggGeom.SphereElems)
						{
							const FVector CW = BoneWorldXf.TransformPosition(Sph.Center);
							const double R = static_cast<double>(Sph.Radius) * UniformScale;
							for (const FVector& D : SphereDirs) EvalExternalSurfacePt(CW + D * R, D);
						}
						for (const FKSphylElem& Cap : BS->AggGeom.SphylElems)
						{
							const FTransform CapW = Cap.GetTransform() * BoneWorldXf;
							const FVector CW = CapW.GetLocation();
							const FVector AxisW = CapW.GetUnitAxis(EAxis::Z).GetSafeNormal();
							const FVector RadA = CapW.GetUnitAxis(EAxis::X).GetSafeNormal();
							const FVector RadB = CapW.GetUnitAxis(EAxis::Y).GetSafeNormal();
							const double R = static_cast<double>(Cap.Radius) * UniformScale;
							const double HalfL = static_cast<double>(Cap.Length) * 0.5 * UniformScale;
							const FVector RadialDirs[4] = { RadA, -RadA, RadB, -RadB };
							for (const double S : { -1.0, 0.0, 1.0 })
							{
								const FVector RingC = CW + AxisW * (S * HalfL);
								for (const FVector& D : RadialDirs) EvalExternalSurfacePt(RingC + D * R, D);
							}
							EvalExternalSurfacePt(CW + AxisW * (HalfL + R), AxisW);
							EvalExternalSurfacePt(CW - AxisW * (HalfL + R), -AxisW);
						}
						for (const FKTaperedCapsuleElem& TCap : BS->AggGeom.TaperedCapsuleElems)
						{
							const FTransform CapW = TCap.GetTransform() * BoneWorldXf;
							const FVector CW = CapW.GetLocation();
							const FVector AxisW = CapW.GetUnitAxis(EAxis::Z).GetSafeNormal();
							const FVector RadA = CapW.GetUnitAxis(EAxis::X).GetSafeNormal();
							const FVector RadB = CapW.GetUnitAxis(EAxis::Y).GetSafeNormal();
							const double R0 = static_cast<double>(TCap.Radius0) * UniformScale;
							const double R1 = static_cast<double>(TCap.Radius1) * UniformScale;
							const double HalfL = static_cast<double>(TCap.Length) * 0.5 * UniformScale;
							const FVector RadialDirs[4] = { RadA, -RadA, RadB, -RadB };
							for (const FVector& D : RadialDirs)
							{
								EvalExternalSurfacePt(CW + AxisW * HalfL + D * R0, D);
								EvalExternalSurfacePt(CW + D * (0.5 * (R0 + R1)), D);
								EvalExternalSurfacePt(CW - AxisW * HalfL + D * R1, D);
							}
							EvalExternalSurfacePt(CW + AxisW * (HalfL + R0), AxisW);
							EvalExternalSurfacePt(CW - AxisW * (HalfL + R1), -AxisW);
						}
					}
				}
			}
		}

		// 5c. Low-FPS Fixed-Substeps Tunneling Risk Audit (UE 5.9 DynamicSubstepDeltaTime defaults to 0 -> fixed SubdivisionCount)
		if (OptionalAnimationAsset != nullptr && IsValid(OptionalAnimationAsset))
		{
			const float PlayLen = OptionalAnimationAsset->GetPlayLength();
			if (PlayLen > 0.05f)
			{
				// Prefer ClothMesh when compatible; fall back to external IKRetarget driver mesh on cross-skeleton clips
				// scaled by retargeted target-to-driver leg-length / component-scale proportions!
				USkeletalMesh* SpeedMesh = ClothMesh;
				TArray<FTransform> SpeedRefCS = RefCS;
				int32 SThighL = ThighLIdx, SThighR = ThighRIdx, SCalfL = CalfLIdx, SCalfR = CalfRIdx, SPelvis = PelvisIdx;
				auto RebuildSpeedSkelState = [&](const USkeletalMesh* InSpeedMesh)
				{
					if (!InSpeedMesh) return;
					const FReferenceSkeleton& SRef = InSpeedMesh->GetRefSkeleton();
					SpeedRefCS.SetNum(SRef.GetNum());
					const TArray<FTransform>& SLocal = SRef.GetRefBonePose();
					for (int32 sb = 0; sb < SRef.GetNum(); ++sb)
					{
						const int32 SP = SRef.GetParentIndex(sb);
						SpeedRefCS[sb] = (SP != INDEX_NONE && SP < sb && SLocal.IsValidIndex(sb))
							? (SLocal[sb] * SpeedRefCS[SP])
							: (SLocal.IsValidIndex(sb) ? SLocal[sb] : FTransform::Identity);
						SpeedRefCS[sb].NormalizeRotation();
					}
					FVector DUp, DLeft, DFwd;
					DeriveSkeletonAxesAndThighs(SRef, SpeedRefCS, DUp, DLeft, DFwd, SThighL, SThighR, SCalfL, SCalfR, SPelvis);
				};
				if (!SpeedMesh)
				{
					if (USkeletalMeshComponent* PoseT = WeakPrePoseTarget.Get(); IsValid(PoseT) && PoseT->GetSkeletalMeshAsset())
					{
						SpeedMesh = PoseT->GetSkeletalMeshAsset();
						RebuildSpeedSkelState(SpeedMesh);
					}
				}
				double PropRatio = 1.0;
				{
					TArray<FTransform> ProbeCS;
					if (!SpeedMesh || !TryEvaluateAnimPoseCS(SpeedMesh, OptionalAnimationAsset, 0.0f, SpeedRefCS, ProbeCS))
					{
						if (USkeletalMeshComponent* ExtDrv = WeakPreExternalDriver.Get(); IsValid(ExtDrv) && ExtDrv->GetSkeletalMeshAsset())
						{
							SpeedMesh = ExtDrv->GetSkeletalMeshAsset();
							RebuildSpeedSkelState(SpeedMesh);

							// Compute strictly like-to-like target-to-driver leg-length ratio (calf-to-calf, else thigh-to-thigh)
							// so garments lacking calf bones never compare Pelvis->Thigh against driver Pelvis->Calf.
							auto MeasurePairSpanCm = [](const TArray<FTransform>& InRefCS, int32 InPelvis, int32 InBoneL, int32 InBoneR) -> double
							{
								if (InPelvis == INDEX_NONE || !InRefCS.IsValidIndex(InPelvis)) return 0.0;
								const FVector PO = InRefCS[InPelvis].GetLocation();
								double Sum = 0.0;
								int32 Cnt = 0;
								auto TryAdd = [&](int32 Idx)
								{
									if (Idx != INDEX_NONE && InRefCS.IsValidIndex(Idx))
									{
										const double D = FVector::Distance(PO, InRefCS[Idx].GetLocation());
										if (D > 5.0) { Sum += D; ++Cnt; }
									}
								};
								TryAdd(InBoneL);
								TryAdd(InBoneR);
								return (Cnt > 0) ? (Sum / static_cast<double>(Cnt)) : 0.0;
							};

							double TargetCalfCm = MeasurePairSpanCm(RefCS, PelvisIdx, CalfLIdx, CalfRIdx);
							double TargetThighCm = MeasurePairSpanCm(RefCS, PelvisIdx, ThighLIdx, ThighRIdx);
							bool bCalfFromPoseTarget = false;
							bool bThighFromPoseTarget = false;
							if (TargetCalfCm <= 5.0 || TargetThighCm <= 5.0)
							{
								if (USkeletalMeshComponent* PTarget = WeakPrePoseTarget.Get(); IsValid(PTarget) && PTarget->GetSkeletalMeshAsset())
								{
									const FReferenceSkeleton& PRef = PTarget->GetSkeletalMeshAsset()->GetRefSkeleton();
									TArray<FTransform> PRefCS;
									PRefCS.SetNum(PRef.GetNum());
									const TArray<FTransform>& PLocal = PRef.GetRefBonePose();
									for (int32 pb = 0; pb < PRef.GetNum(); ++pb)
									{
										const int32 PP = PRef.GetParentIndex(pb);
										PRefCS[pb] = (PP != INDEX_NONE && PP < pb && PLocal.IsValidIndex(pb))
											? (PLocal[pb] * PRefCS[PP])
											: (PLocal.IsValidIndex(pb) ? PLocal[pb] : FTransform::Identity);
										PRefCS[pb].NormalizeRotation();
									}
									FVector PUp, PLeft, PFwd;
									int32 PTL, PTR, PCL, PCR, PPelv;
									DeriveSkeletonAxesAndThighs(PRef, PRefCS, PUp, PLeft, PFwd, PTL, PTR, PCL, PCR, PPelv);
									if (TargetCalfCm <= 5.0)
									{
										TargetCalfCm = MeasurePairSpanCm(PRefCS, PPelv, PCL, PCR);
										bCalfFromPoseTarget = (TargetCalfCm > 5.0);
									}
									if (TargetThighCm <= 5.0)
									{
										TargetThighCm = MeasurePairSpanCm(PRefCS, PPelv, PTL, PTR);
										bThighFromPoseTarget = (TargetThighCm > 5.0);
									}
								}
							}
							const double DriverCalfCm = MeasurePairSpanCm(SpeedRefCS, SPelvis, SCalfL, SCalfR);
							const double DriverThighCm = MeasurePairSpanCm(SpeedRefCS, SPelvis, SThighL, SThighR);
							bool bUsedPoseTargetMetric = false;
							if (TargetCalfCm > 5.0 && DriverCalfCm > 5.0)
							{
								PropRatio = TargetCalfCm / DriverCalfCm;
								bUsedPoseTargetMetric = bCalfFromPoseTarget;
							}
							else if (TargetThighCm > 5.0 && DriverThighCm > 5.0)
							{
								PropRatio = TargetThighCm / DriverThighCm;
								bUsedPoseTargetMetric = bThighFromPoseTarget;
							}
							// Map PoseTarget-local ref span into ClothMesh-local space when component scales differ.
							if (bUsedPoseTargetMetric)
							{
								if (USkeletalMeshComponent* PTarget = WeakPrePoseTarget.Get(); IsValid(PTarget))
								{
									if (USkinnedMeshComponent* CScaleComp = WeakClothSkinned.Get(); IsValid(CScaleComp))
									{
										const double PScale = PTarget->GetComponentScale().GetAbsMax();
										const double CScale = CScaleComp->GetComponentScale().GetAbsMax();
										if (FMath::IsFinite(PScale) && FMath::IsFinite(CScale) && PScale > 1.0e-3 && CScale > 1.0e-3)
										{
											PropRatio *= (PScale / CScale);
										}
									}
								}
							}
						}
					}
				}
				// Preserve unscaled ClothMesh-space travel on same-skeleton clips; only scale cross-skeleton driver speeds into ClothMesh space.
				const float RetargetSpeedScale = (SpeedMesh != ClothMesh)
					? FMath::Clamp(static_cast<float>(PropRatio), 0.1f, 10.0f)
					: 1.0f;
				if (SpeedMesh && (SCalfL != INDEX_NONE || SCalfR != INDEX_NONE || SThighL != INDEX_NONE || SThighR != INDEX_NONE))
				{
					constexpr int32 SpeedSamples = 12;
					const float SampleStepSec = PlayLen / static_cast<float>(SpeedSamples);
					TArray<FTransform> PrevCS;
					float PrevSampleT = 0.0f;
					bool bHasPrev = false;
					const int32 TrackedBones[4] = { SThighL, SThighR, SCalfL, SCalfR };
					for (int32 si = 0; si <= SpeedSamples; ++si)
					{
						const float CurSampleT = FMath::Min(PlayLen, static_cast<float>(si) * SampleStepSec);
						TArray<FTransform> CurCS;
						if (!TryEvaluateAnimPoseCS(SpeedMesh, OptionalAnimationAsset, CurSampleT, SpeedRefCS, CurCS))
						{
							continue;
						}
						const float ActualDt = CurSampleT - PrevSampleT;
						if (bHasPrev && ActualDt > 1.0e-4f)
						{
							const FVector CurOrigin = (SPelvis != INDEX_NONE && CurCS.IsValidIndex(SPelvis)) ? CurCS[SPelvis].GetLocation() : FVector::ZeroVector;
							const FVector PrevOrigin = (SPelvis != INDEX_NONE && PrevCS.IsValidIndex(SPelvis)) ? PrevCS[SPelvis].GetLocation() : FVector::ZeroVector;
							for (const int32 BIdx : TrackedBones)
							{
								if (BIdx != INDEX_NONE && CurCS.IsValidIndex(BIdx) && PrevCS.IsValidIndex(BIdx))
								{
									const FVector CurRel = CurCS[BIdx].GetLocation() - CurOrigin;
									const FVector PrevRel = PrevCS[BIdx].GetLocation() - PrevOrigin;
									const float SpeedCmS = static_cast<float>(FVector::Distance(CurRel, PrevRel) / ActualDt) * RetargetSpeedScale;
									if (FMath::IsFinite(SpeedCmS))
									{
										Report.PeakAnimatedLimbSpeedCmPerSec = FMath::Max(Report.PeakAnimatedLimbSpeedCmPerSec, SpeedCmS);
									}
								}
							}
						}
						PrevCS = MoveTemp(CurCS);
						PrevSampleT = CurSampleT;
						bHasPrev = true;
					}
					const int32 EffSubdivs = (Report.ReflectedSolverSubdivisionCount > 0) ? Report.ReflectedSolverSubdivisionCount : 1;
					const float TargetFps = FMath::Max(Config.LowFpsStressTargetFps, 10.0f);
					Report.EstimatedLowFpsTravelPerSubstepCm = (Report.PeakAnimatedLimbSpeedCmPerSec / TargetFps) / static_cast<float>(EffSubdivs);
				}
			}
		}

		if (Config.bFlagDynamicExternalClothColliders && Report.ExternalDynamicBoneCollisionCount > 0)
		{
			Report.FailureCodes.AddUnique(TEXT("CLOTH_EXTERNAL_COLLIDER_NO_SUBSTEP_INTERP"));
			FClothSolverOffender Off;
			Off.AssetOrSectionName = Report.TargetName;
			Off.IssueType = TEXT("EXTERNAL_COLLIDER_NO_SUBSTEP_INTERP");
			Off.BoneName = Report.WorstExternalColliderBoneName.IsEmpty() ? TEXT("ExternalClothCollisionSource") : Report.WorstExternalColliderBoneName;
			Off.SeverityValue = (Report.WorstExternalColliderSkinOvershootMm > 0.0f)
				? Report.WorstExternalColliderSkinOvershootMm
				: static_cast<float>(Report.ExternalDynamicBoneCollisionCount);
			Off.Detail = FString::Printf(
				TEXT("%d dynamic-bone primitives across %d AddClothCollisionSource(s) (UE 5.9 ExtractCollisions strips BoneIndex=INDEX_NONE -> zero substep interpolation & zero CCD; worst skin overshoot=%.1f mm on %s)."),
				Report.ExternalDynamicBoneCollisionCount,
				Report.ExternalCollisionSourceCount,
				Report.WorstExternalColliderSkinOvershootMm,
				*Off.BoneName);
			Offenders.Add(Off);
		}
		if (Config.MaxAllowedLowFpsSubstepTravelCm > 0.0f &&
			Report.ReflectedSolverSubdivisionCount > 0 &&
			Report.PeakAnimatedLimbSpeedCmPerSec >= 40.0f &&
			Report.EstimatedLowFpsTravelPerSubstepCm > Config.MaxAllowedLowFpsSubstepTravelCm)
		{
			Report.FailureCodes.AddUnique(TEXT("CLOTH_FIXED_SUBSTEPS_LOW_FPS_TUNNEL_RISK"));
			FClothSolverOffender Off;
			Off.AssetOrSectionName = Report.TargetName;
			Off.IssueType = TEXT("FIXED_SUBSTEPS_LOW_FPS_TUNNEL_RISK");
			Off.BoneName = TEXT("calf/thigh");
			Off.SeverityValue = Report.EstimatedLowFpsTravelPerSubstepCm;
			Off.Detail = FString::Printf(
				TEXT("Peak limb speed %.1f cm/s with SubdivisionCount=%d yields %.2f cm/substep at %.0f FPS (> %.2f cm limit)."),
				Report.PeakAnimatedLimbSpeedCmPerSec,
				Report.ReflectedSolverSubdivisionCount,
				Report.EstimatedLowFpsTravelPerSubstepCm,
				Config.LowFpsStressTargetFps,
				Config.MaxAllowedLowFpsSubstepTravelCm);
			Offenders.Add(Off);
		}
		if (Report.bMeasuredInterThighSuction && Report.InterThighSuctionVertCount >= 3 && Report.WorstInterThighSuctionMm > Report.AllowedInterThighSuctionMm)
		{
			Report.FailureCodes.AddUnique(TEXT("CLOTH_STRIDE_INTER_THIGH_SUCTION"));
		}

		Report.bPassed = (Report.FailureCodes.Num() == 0);
		Report.FailureCode = Report.bPassed ? TEXT("NONE") : Report.FailureCodes[0];

		// 6. Optional 4-panel pure-C++ diagnostic strip PNG
		if (!Config.OptionalDiagnosticStripPngPath.IsEmpty() && NumEvalV >= 3 && EvalIdx.Num() >= 3)
		{
			const int32 Res = FMath::Clamp(Config.StripResolution, 160, 1024);
			const int32 FooterH = 26;
			const int32 StripW = Res * 4;
			const int32 StripH = Res + FooterH;

			if (!CombinedBounds.IsValid)
			{
				for (const FVector3f& V : EvalPos)
				{
					if (!V.ContainsNaN() && V.GetAbsMax() < 1.0e5f) CombinedBounds += FVector(V);
				}
			}
			const bool bHaveMatchedRest = (CombinedRestPos.Num() >= 3 && CombinedIndices.Num() >= 3);
			const TArray<FVector3f>& RestDrawPos = bHaveMatchedRest ? CombinedRestPos : EvalPos;
			const TArray<uint32>& RestDrawIdx = bHaveMatchedRest ? CombinedIndices : EvalIdx;
			TArray<FSimLineSeg> EmptyLines;
			TArray<FSimPointDot> EmptyDots;

			TArray<FColor> P1, P2, P3, P4;
			RenderOrthoClothPanel(
				RestDrawPos, RestDrawIdx, PinTetherDots, TetherLines, CombinedBounds,
				-CharFwd, -CharLeft, CharUp, Res,
				TEXT("1 PIN/TETHERS"),
				FString::Printf(TEXT("LIMBTETH=%.0f%% DESYNC=%.0f%%"), Report.LimbAnchoredTetherRatio * 100.0f, Report.DoubleWallPinDesyncRatio * 100.0f),
				P1);
			RenderOrthoClothPanel(
				EvalPos, EvalIdx, EmptyDots, EmptyLines, CombinedBounds,
				-CharLeft, CharFwd, CharUp, Res,
				TEXT("2 LIVE SIM SIDE"),
				FString::Printf(TEXT("LIVE=%d FRIC=%.2f TETH=%.2f"), Report.bReadLiveClothSimData ? 1 : 0, Report.ReflectedFrictionCoefficient, Report.ReflectedTetherScaleLow),
				P2);
			RenderOrthoClothPanel(
				EvalPos, EvalIdx, FoldDots, EmptyLines, CombinedBounds,
				-CharFwd, -CharLeft, CharUp, Res,
				TEXT("3 SELF-FOLD"),
				FString::Printf(TEXT("PEAK=%.0fDEG GASH=%d"), Report.WorstSelfFoldCreaseDeg, Report.SelfFoldGashEdgeCount),
				P3);
			RenderCrossSectionPanel(
				SliceClothPts, SliceSuctionPts, SliceThighL, SliceThighR, bHasSliceThighs, Res,
				TEXT("4 THIGH SLICE"),
				FString::Printf(TEXT("SUCT=%.1fMM SLIP=%.2f"), Report.WorstInterThighSuctionMm, Report.SubClothTangentialSlipRatio),
				P4);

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
			const FString Footer = FString::Printf(TEXT("CLOTH SOLVER OPTICS | %s | %s | LIMBTETH=%.0f%% DESYNC=%.0f%% FOLD=%.0fDEG(%d) SLIP=%.2f SUCT=%.1fMM"),
				Report.bPassed ? TEXT("PASS") : *Report.FailureCode,
				*Report.TargetName,
				Report.LimbAnchoredTetherRatio * 100.0f,
				Report.DoubleWallPinDesyncRatio * 100.0f,
				Report.WorstSelfFoldCreaseDeg,
				Report.SelfFoldGashEdgeCount,
				Report.SubClothTangentialSlipRatio,
				Report.WorstInterThighSuctionMm);
			DrawBitmapText(Strip, StripW, StripH, Footer, 8, Res + 8,
				Report.bPassed ? FColor(115, 240, 150, 255) : FColor(255, 110, 110, 255), 1);

			if (SaveColorBufferToPng(Config.OptionalDiagnosticStripPngPath, StripW, StripH, Strip))
			{
				Report.DiagnosticStripPngPath = Config.OptionalDiagnosticStripPngPath;
			}
		}

		// 7. Serialize SummaryJson & SummaryLog
		TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
		Root->SetBoolField(TEXT("passed"), Report.bPassed);
		Root->SetBoolField(TEXT("usedHardwareRhi"), Report.bUsedHardwareRhi);
		Root->SetBoolField(TEXT("readLiveClothSimData"), Report.bReadLiveClothSimData);
		Root->SetStringField(TEXT("targetName"), Report.TargetName);
		Root->SetStringField(TEXT("underlyingBodyName"), Report.UnderlyingBodyName);
		Root->SetStringField(TEXT("failureCode"), Report.FailureCode);
		Root->SetNumberField(TEXT("evaluatedLod"), Report.EvaluatedLod);
		Root->SetNumberField(TEXT("auditedClothingAssetCount"), Report.AuditedClothingAssetCount);
		Root->SetNumberField(TEXT("simVertexCount"), Report.SimVertexCount);
		Root->SetNumberField(TEXT("kinematicVertexCount"), Report.KinematicVertexCount);
		Root->SetNumberField(TEXT("dynamicVertexCount"), Report.DynamicVertexCount);
		Root->SetNumberField(TEXT("auditedTorsoSkirtTetherCount"), Report.AuditedTorsoSkirtTetherCount);
		Root->SetNumberField(TEXT("limbAnchoredTetherCount"), Report.LimbAnchoredTetherCount);
		Root->SetNumberField(TEXT("limbAnchoredTetherRatio"), Report.LimbAnchoredTetherRatio);
		Root->SetStringField(TEXT("worstLimbAnchorBoneName"), Report.WorstLimbAnchorBoneName);
		Root->SetNumberField(TEXT("pairedDoubleWallVertCount"), Report.PairedDoubleWallVertCount);
		Root->SetNumberField(TEXT("doubleWallPinDesyncCount"), Report.DoubleWallPinDesyncCount);
		Root->SetNumberField(TEXT("doubleWallPinDesyncRatio"), Report.DoubleWallPinDesyncRatio);
		Root->SetBoolField(TEXT("reflectedChaosConfig"), Report.bReflectedChaosConfig);
		Root->SetNumberField(TEXT("reflectedFrictionCoefficient"), Report.ReflectedFrictionCoefficient);
		Root->SetNumberField(TEXT("reflectedTetherScaleLow"), Report.ReflectedTetherScaleLow);
		Root->SetNumberField(TEXT("reflectedFlatnessRatioLow"), Report.ReflectedFlatnessRatioLow);
		Root->SetBoolField(TEXT("reflectedUseSelfCollisions"), Report.bReflectedUseSelfCollisions);
		Root->SetBoolField(TEXT("reflectedUseSelfIntersections"), Report.bReflectedUseSelfIntersections);
		Root->SetBoolField(TEXT("reflectedUseCCD"), Report.bReflectedUseCCD);
		Root->SetNumberField(TEXT("reflectedSolverIterationCount"), Report.ReflectedSolverIterationCount);
		Root->SetNumberField(TEXT("reflectedSolverMaxIterationCount"), Report.ReflectedSolverMaxIterationCount);
		Root->SetNumberField(TEXT("reflectedSolverSubdivisionCount"), Report.ReflectedSolverSubdivisionCount);
		Root->SetNumberField(TEXT("simToRenderVertexRatio"), Report.SimToRenderVertexRatio);
		Root->SetBoolField(TEXT("hiddenComponentSimulatingLeak"), Report.bHiddenComponentSimulatingLeak);
		Root->SetNumberField(TEXT("auditedMappedRenderVertexCount"), Report.AuditedMappedRenderVertexCount);
		Root->SetNumberField(TEXT("causticMappingVertexCount"), Report.CausticMappingVertexCount);
		Root->SetNumberField(TEXT("maxMappingBarycentricAbs"), Report.MaxMappingBarycentricAbs);
		Root->SetNumberField(TEXT("maxMappingNormalDistCm"), Report.MaxMappingNormalDistCm);
		Root->SetNumberField(TEXT("unweldedSeamTearPairCount"), Report.UnweldedSeamTearPairCount);
		Root->SetNumberField(TEXT("maxSeamMappingDriverJumpCm"), Report.MaxSeamMappingDriverJumpCm);
		Root->SetNumberField(TEXT("isolatedStaticPinVertexCount"), Report.IsolatedStaticPinVertexCount);
		Root->SetNumberField(TEXT("abruptKinematicCliffEdgeCount"), Report.AbruptKinematicCliffEdgeCount);
		Root->SetNumberField(TEXT("postBindDriftVertexCount"), Report.PostBindDriftVertexCount);
		Root->SetNumberField(TEXT("maxPostBindRestDriftMm"), Report.MaxPostBindRestDriftMm);
		Root->SetNumberField(TEXT("invertedMappingNormalVertexCount"), Report.InvertedMappingNormalVertexCount);
		Root->SetNumberField(TEXT("zeroSlackDynamicTissueVertCount"), Report.ZeroSlackDynamicTissueVertCount);
		Root->SetNumberField(TEXT("reflectedCollisionThicknessCm"), Report.ReflectedCollisionThicknessCm);
		Root->SetNumberField(TEXT("reflectedEffectiveEdgeStiffnessMin"), Report.ReflectedEffectiveEdgeStiffnessMin);
		Root->SetNumberField(TEXT("reflectedEffectiveAreaStiffnessMin"), Report.ReflectedEffectiveAreaStiffnessMin);
		Root->SetNumberField(TEXT("reflectedEffectiveTetherStiffnessMin"), Report.ReflectedEffectiveTetherStiffnessMin);
		Root->SetNumberField(TEXT("reflectedEffectiveAnimDriveStiffnessMax"), Report.ReflectedEffectiveAnimDriveStiffnessMax);
		Root->SetNumberField(TEXT("expStiffnessDeadZoneConstraintCount"), Report.ExpStiffnessDeadZoneConstraintCount);
		Root->SetNumberField(TEXT("swayContaminatedBoneWeightVertCount"), Report.SwayContaminatedBoneWeightVertCount);
		Root->SetNumberField(TEXT("maxSwayContaminantBoneWeight"), Report.MaxSwayContaminantBoneWeight);
		Root->SetNumberField(TEXT("inducedAnimDriveSwayMm"), Report.InducedAnimDriveSwayMm);
		Root->SetStringField(TEXT("worstSwayContaminantBoneName"), Report.WorstSwayContaminantBoneName);
		Root->SetNumberField(TEXT("worstSelfFoldCreaseDeg"), Report.WorstSelfFoldCreaseDeg);
		Root->SetNumberField(TEXT("selfFoldGashEdgeCount"), Report.SelfFoldGashEdgeCount);
		Root->SetBoolField(TEXT("measuredSubClothSlip"), Report.bMeasuredSubClothSlip);
		Root->SetNumberField(TEXT("subClothTangentialSlipRatio"), Report.SubClothTangentialSlipRatio);
		Root->SetBoolField(TEXT("measuredInterThighSuction"), Report.bMeasuredInterThighSuction);
		Root->SetNumberField(TEXT("liveSagittalThighSplitCm"), Report.LiveSagittalThighSplitCm);
		Root->SetNumberField(TEXT("allowedInterThighSuctionMm"), Report.AllowedInterThighSuctionMm);
		Root->SetNumberField(TEXT("worstInterThighSuctionMm"), Report.WorstInterThighSuctionMm);
		Root->SetNumberField(TEXT("interThighSuctionVertCount"), Report.InterThighSuctionVertCount);
		Root->SetNumberField(TEXT("externalCollisionSourceCount"), Report.ExternalCollisionSourceCount);
		Root->SetNumberField(TEXT("externalCollisionPrimitiveCount"), Report.ExternalCollisionPrimitiveCount);
		Root->SetNumberField(TEXT("externalDynamicBoneCollisionCount"), Report.ExternalDynamicBoneCollisionCount);
		Root->SetNumberField(TEXT("worstExternalColliderSkinOvershootMm"), Report.WorstExternalColliderSkinOvershootMm);
		Root->SetStringField(TEXT("worstExternalColliderBoneName"), Report.WorstExternalColliderBoneName);
		Root->SetNumberField(TEXT("peakAnimatedLimbSpeedCmPerSec"), Report.PeakAnimatedLimbSpeedCmPerSec);
		Root->SetNumberField(TEXT("estimatedLowFpsTravelPerSubstepCm"), Report.EstimatedLowFpsTravelPerSubstepCm);

		TArray<TSharedPtr<FJsonValue>> CodesArr;
		for (const FString& C : Report.FailureCodes) CodesArr.Add(MakeShared<FJsonValueString>(C));
		Root->SetArrayField(TEXT("failureCodes"), CodesArr);

		TArray<TSharedPtr<FJsonValue>> OffArr;
		for (const FClothSolverOffender& O : Report.TopOffenders)
		{
			TSharedRef<FJsonObject> Obj = MakeShared<FJsonObject>();
			Obj->SetStringField(TEXT("assetOrSectionName"), O.AssetOrSectionName);
			Obj->SetStringField(TEXT("issueType"), O.IssueType);
			Obj->SetStringField(TEXT("boneName"), O.BoneName);
			Obj->SetNumberField(TEXT("severityValue"), O.SeverityValue);
			Obj->SetStringField(TEXT("detail"), O.Detail);
			OffArr.Add(MakeShared<FJsonValueObject>(Obj));
		}
		Root->SetArrayField(TEXT("topOffenders"), OffArr);

		const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Report.SummaryJson);
		FJsonSerializer::Serialize(Root, Writer);

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — ClothSolverOptics] %s (%s) | Target=%s Assets=%d SimV=%d(Kin=%d,Dyn=%d) LiveSim=%d | LimbTeth=%.1f%%(%d/%d,%s) Desync=%.1f%%(%d/%d) ZeroSlack=%d ExtDynCol=%d(Ovr=%.1fmm) LowFpsStep=%.2fcm | Fold=%.1fdeg(%d) Slip=%.2f(meas=%d) Suction=%.1fmm/%0.1fmm(%dV)"),
			Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
			*Report.FailureCode,
			*Report.TargetName,
			Report.AuditedClothingAssetCount,
			Report.SimVertexCount,
			Report.KinematicVertexCount,
			Report.DynamicVertexCount,
			Report.bReadLiveClothSimData ? 1 : 0,
			Report.LimbAnchoredTetherRatio * 100.0f,
			Report.LimbAnchoredTetherCount,
			Report.AuditedTorsoSkirtTetherCount,
			*Report.WorstLimbAnchorBoneName,
			Report.DoubleWallPinDesyncRatio * 100.0f,
			Report.DoubleWallPinDesyncCount,
			Report.PairedDoubleWallVertCount,
			Report.ZeroSlackDynamicTissueVertCount,
			Report.ExternalDynamicBoneCollisionCount,
			Report.WorstExternalColliderSkinOvershootMm,
			Report.EstimatedLowFpsTravelPerSubstepCm,
			Report.WorstSelfFoldCreaseDeg,
			Report.SelfFoldGashEdgeCount,
			Report.SubClothTangentialSlipRatio,
			Report.bMeasuredSubClothSlip ? 1 : 0,
			Report.WorstInterThighSuctionMm,
			Report.AllowedInterThighSuctionMm,
			Report.InterThighSuctionVertCount);

		return Report;
	}
}

#endif // ADO_WITH_CLOTH_SOLVER_OPTICS

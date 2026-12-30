// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ Consecutive Rendered-Frame Cloth Temporal Jitter, Shading-Normal Flicker &
// CPU-Solver vs. GPU-Deformer Attribution Optics Lens (ZERO UHT macros).

#include "ADO/ADO_ClothTemporalJitterOptics.h"

#if ADO_WITH_CLOTH_TEMPORAL_JITTER

#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Animation/AnimSequenceBase.h"
#include "Animation/AnimSingleNodeInstance.h"
#include "ClothingSystemRuntimeTypes.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkinnedAsset.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "Misc/App.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "RenderingThread.h"
#include "RHI.h"
#include "SceneInterface.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UObject/UnrealType.h"

namespace ADO_NS
{
	namespace ClothTemporalJitterInternal
	{
		static float PercentileSorted(const TArray<float>& Sorted, float Q)
		{
			if (Sorted.Num() == 0) return 0.0f;
			const float Clamped = FMath::Clamp(Q, 0.0f, 1.0f);
			const float Pos = Clamped * static_cast<float>(Sorted.Num() - 1);
			const int32 Lo = FMath::Clamp(FMath::FloorToInt32(Pos), 0, Sorted.Num() - 1);
			const int32 Hi = FMath::Clamp(Lo + 1, 0, Sorted.Num() - 1);
			return FMath::Lerp(Sorted[Lo], Sorted[Hi], Pos - static_cast<float>(Lo));
		}

		struct FSequenceJitterStats
		{
			float GlobalRmsMm = 0.0f;
			float GlobalP95Mm = 0.0f;
			float GlobalPeakSnapMm = 0.0f;
			float BustRmsMm = 0.0f;
			float BustP95Mm = 0.0f;
			float BustPeakSnapMm = 0.0f;
			float BustSignFlipRate = 0.0f;
			float BustNormalP95Deg = 0.0f;
			float BustPeakNormalDeg = 0.0f;
			float PeakNormalDeg = 0.0f;
			TArray<float> PerVertRmsMm;
			TArray<float> PerVertPeakSnapMm;
			TArray<int32> PerVertPeakFrame;
			TArray<float> FrameBustSnapMm;
		};

		static float ComputeConversationPixelShimmerPx(float BustP95Mm, const FClothTemporalJitterConfig& Cfg)
		{
			if (BustP95Mm <= 0.0f) return 0.0f;
			const double SafeDistCm = FMath::Max(static_cast<double>(Cfg.ConversationCameraDistanceCm), 15.0);
			const double HalfFovRad = FMath::DegreesToRadians(FMath::Clamp(static_cast<double>(Cfg.ConversationCameraFovDeg), 15.0, 120.0) * 0.5);
			const double TanHalf = FMath::Max(FMath::Tan(HalfFovRad), 0.05);
			const double ViewportH = FMath::Max(static_cast<double>(Cfg.ConversationViewportHeightPx), 240.0);
			const double PxPerCm = ViewportH / (2.0 * SafeDistCm * TanHalf);
			return static_cast<float>(static_cast<double>(BustP95Mm) * 0.1 * PxPerCm);
		}

		static FString ClassifyJitterVertexRegion(
			const FVector& WorldPos,
			bool bInBustMask,
			const FIntrinsicCharacterFrame* OptionalCharFrame,
			const FAnatomicalBustRegion* OptionalBustRegion)
		{
			if (bInBustMask) return TEXT("Bust");
			if (!OptionalCharFrame || !OptionalBustRegion || !OptionalBustRegion->bValid)
			{
				return TEXT("Garment");
			}
			const FVector Rel = WorldPos - OptionalCharFrame->Origin;
			const double U = FVector::DotProduct(Rel, OptionalCharFrame->UpAxis);
			const double LA = FMath::Abs(FVector::DotProduct(Rel, OptionalCharFrame->LeftAxis));
			if (LA > OptionalBustRegion->TorsoHalfWidthCm * 1.05 && U >= OptionalBustRegion->PelvisUp - OptionalBustRegion->TorsoSpanCm * 0.35)
			{
				return TEXT("Sleeves");
			}
			if (U >= OptionalBustRegion->CollarUp - 3.0)
			{
				return TEXT("Shoulders");
			}
			if (U >= OptionalBustRegion->PelvisUp - 8.0 && U < OptionalBustRegion->UnderbustUp)
			{
				return TEXT("Waist");
			}
			if (U < OptionalBustRegion->PelvisUp - 8.0)
			{
				return TEXT("Skirt");
			}
			return TEXT("Torso");
		}

		static void PopulateTopJitterOffenders(
			FClothTemporalJitterReport& Report,
			const TArray<TArray<FVector>>& RenderedFrames,
			const FSequenceJitterStats& PostStats,
			const FSequenceJitterStats* OptionalPreStats,
			const TBitArray<>* OptionalBustMask,
			const FIntrinsicCharacterFrame* OptionalCharFrame,
			const FAnatomicalBustRegion* OptionalBustRegion,
			bool bBustFailed)
		{
			Report.TopOffenders.Reset();
			const int32 NumV = PostStats.PerVertPeakSnapMm.Num();
			if (NumV == 0 || RenderedFrames.Num() == 0) return;

			struct FCandOff
			{
				int32 VertIdx = INDEX_NONE;
				bool bInBust = false;
				float PostPeakMm = 0.0f;
				float PrePeakMm = 0.0f;
				float PostRmsMm = 0.0f;
				int32 PeakFrame = -1;
			};
			TArray<FCandOff> Cands;
			Cands.Reserve(64);
			for (int32 v = 0; v < NumV; ++v)
			{
				const float PeakMm = PostStats.PerVertPeakSnapMm[v];
				const float RmsMm = PostStats.PerVertRmsMm.IsValidIndex(v) ? PostStats.PerVertRmsMm[v] : 0.0f;
				if (PeakMm < 0.50f && RmsMm < 0.35f) continue;
				FCandOff C;
				C.VertIdx = v;
				C.bInBust = (OptionalBustMask != nullptr && OptionalBustMask->IsValidIndex(v) && (*OptionalBustMask)[v]);
				C.PostPeakMm = PeakMm;
				C.PrePeakMm = (OptionalPreStats && OptionalPreStats->PerVertPeakSnapMm.IsValidIndex(v)) ? OptionalPreStats->PerVertPeakSnapMm[v] : -1.0f;
				C.PostRmsMm = RmsMm;
				C.PeakFrame = PostStats.PerVertPeakFrame.IsValidIndex(v) ? PostStats.PerVertPeakFrame[v] : -1;
				Cands.Add(C);
			}
			// Sort strictly by PostPeakMm descending so pure global worst offenders (e.g., 78.9 mm Skirt snaps)
			// are never hidden behind passing 1.5 mm Bust vertices! Reserve up to 4 global slots + up to 4 bust
			// slots (bust first ONLY when Bust itself breached a gate; global worst first otherwise).
			Cands.Sort([](const FCandOff& A, const FCandOff& B)
			{
				const float PA = FMath::IsFinite(A.PostPeakMm) ? A.PostPeakMm : 0.0f;
				const float PB = FMath::IsFinite(B.PostPeakMm) ? B.PostPeakMm : 0.0f;
				if (PA != PB)
				{
					return PA > PB;
				}
				return A.VertIdx < B.VertIdx;
			});

			TArray<FCandOff> Selected;
			Selected.Reserve(8);
			TSet<int32> SeenVerts;
			auto AddMatching = [&](bool bRequireBust, int32 MaxAdd)
			{
				int32 Added = 0;
				for (const FCandOff& C : Cands)
				{
					if (Added >= MaxAdd || Selected.Num() >= 8) break;
					if (bRequireBust && !C.bInBust) continue;
					if (SeenVerts.Contains(C.VertIdx)) continue;
					SeenVerts.Add(C.VertIdx);
					Selected.Add(C);
					++Added;
				}
			};
			if (bBustFailed)
			{
				AddMatching(/*bRequireBust=*/true, 5);
				AddMatching(/*bRequireBust=*/false, 8);
			}
			else
			{
				AddMatching(/*bRequireBust=*/false, 5);
				AddMatching(/*bRequireBust=*/true, 8);
				AddMatching(/*bRequireBust=*/false, 8);
			}

			for (const FCandOff& C : Selected)
			{
				const int32 SafeF = RenderedFrames.IsValidIndex(C.PeakFrame) ? C.PeakFrame : (RenderedFrames.Num() - 1);
				const FVector WorldP = RenderedFrames[SafeF].IsValidIndex(C.VertIdx) ? RenderedFrames[SafeF][C.VertIdx] : FVector::ZeroVector;
				FOpticsVertexOffender Off;
				Off.VertexIndex = C.VertIdx;
				Off.FrameIndex = C.PeakFrame;
				Off.RegionName = ClassifyJitterVertexRegion(WorldP, C.bInBust, OptionalCharFrame, OptionalBustRegion);
				Off.LocationCm = WorldP;
				Off.SeverityMm = C.PostPeakMm;
				Off.SecondaryMetricMm = (C.PrePeakMm >= 0.0f) ? C.PrePeakMm : C.PostRmsMm;
				const float AddedGpu = (C.PrePeakMm >= 0.0f) ? FMath::Max(0.0f, C.PostPeakMm - C.PrePeakMm) : 0.0f;
				Off.IssueType = (C.PrePeakMm >= 0.0f && AddedGpu >= 1.0f) ? TEXT("GPU_JITTER_SNAP") : TEXT("CPU_JITTER_SNAP");
				Off.Detail = FString::Printf(
					TEXT("v=%d frame=%d region=%s PostPeak=%.2fmm(RMS=%.2fmm) CpuPeak=%.2fmm GpuAdded=%.2fmm World=(%.1f,%.1f,%.1f)"),
					C.VertIdx, C.PeakFrame, *Off.RegionName, C.PostPeakMm, C.PostRmsMm,
					(C.PrePeakMm >= 0.0f ? C.PrePeakMm : 0.0f), AddedGpu, WorldP.X, WorldP.Y, WorldP.Z);
				Report.TopOffenders.Add(MoveTemp(Off));
			}

			if (bBustFailed && Report.BustRoiVertexCount > 0 &&
				Report.BustRmsJitterMm >= Report.GlobalRmsJitterMm * 0.85f)
			{
				Report.WorstJitterRegion = TEXT("Bust");
			}
			else if (Cands.Num() > 0)
			{
				// Cands is already sorted strictly by PostPeakMm descending, so Cands[0] is true global worst.
				const FCandOff& BC = Cands[0];
				const int32 SafeF = RenderedFrames.IsValidIndex(BC.PeakFrame) ? BC.PeakFrame : (RenderedFrames.Num() - 1);
				const FVector WorldP = RenderedFrames[SafeF].IsValidIndex(BC.VertIdx) ? RenderedFrames[SafeF][BC.VertIdx] : FVector::ZeroVector;
				Report.WorstJitterRegion = ClassifyJitterVertexRegion(WorldP, BC.bInBust, OptionalCharFrame, OptionalBustRegion);
			}
			else
			{
				Report.WorstJitterRegion = TEXT("None");
			}
		}

		static void CallChaosBoolSetter(UObject* Obj, const TCHAR* FuncName, bool bVal)
		{
			if (!IsValid(Obj)) return;
			if (UFunction* Fn = Obj->FindFunction(FName(FuncName)))
			{
				if (Fn->NumParms == 1 && Fn->ParmsSize >= sizeof(bool))
				{
					TArray<uint8> Parms;
					Parms.SetNumZeroed(Fn->ParmsSize);
					for (TFieldIterator<FProperty> It(Fn); It; ++It)
					{
						if (FBoolProperty* BP = CastField<FBoolProperty>(*It))
						{
							BP->SetPropertyValue_InContainer(Parms.GetData(), bVal);
							break;
						}
					}
					Obj->ProcessEvent(Fn, Parms.GetData());
				}
			}
		}

		static bool ReadChaosBoolProp(const UObject* Obj, const TCHAR* PropName, bool& OutVal)
		{
			if (!IsValid(Obj)) return false;
			if (const FBoolProperty* BP = FindFProperty<FBoolProperty>(Obj->GetClass(), PropName))
			{
				OutVal = BP->GetPropertyValue_InContainer(Obj);
				return true;
			}
			return false;
		}

		struct FMultiZoneFrameRef
		{
			FTransform UpperTorsoXf = FTransform::Identity;
			FTransform PelvisXf = FTransform::Identity;
			FTransform RootXf = FTransform::Identity;
		};

		// Smooth continuous multi-zone blend weights eliminating hard Pelvis-vs-Root horizontal cutoff bands on skirts.
		struct FVertRefZoneBlend
		{
			float PelvisAlpha = 0.0f; // 0 = UpperTorso, 1 = Pelvis
			float RootAlpha = 0.0f;   // 0 = UpperTorso/Pelvis blend, 1 = Root
		};

		static FSequenceJitterStats ComputeSequenceJitter(
			const TArray<TArray<FVector>>& Frames,
			const TArray<TArray<FVector>>* OptionalNormals,
			const TArray<FTransform>* OptionalRefTransforms,
			const TBitArray<>* OptionalBustMask,
			float MinJitterStepMm,
			const TArray<double>* OptionalFrameTimesSec = nullptr,
			const TBitArray<>* OptionalValidVertMask = nullptr,
			const TBitArray<>* OptionalSkipCenterFrameMask = nullptr,
			const TArray<FMultiZoneFrameRef>* OptionalMultiZoneRefs = nullptr,
			const TArray<FVertRefZoneBlend>* OptionalVertRefBlend = nullptr)
		{
			FSequenceJitterStats Stats;
			const int32 NumFrames = Frames.Num();
			if (NumFrames < 3) return Stats;
			const int32 NumVerts = Frames[0].Num();
			if (NumVerts == 0) return Stats;

			Stats.PerVertRmsMm.Init(0.0f, NumVerts);
			Stats.PerVertPeakSnapMm.Init(0.0f, NumVerts);
			Stats.PerVertPeakFrame.Init(-1, NumVerts);
			Stats.FrameBustSnapMm.Init(0.0f, NumFrames);

			const bool bHasMultiZone = (OptionalMultiZoneRefs != nullptr && OptionalMultiZoneRefs->Num() == NumFrames &&
				OptionalVertRefBlend != nullptr && OptionalVertRefBlend->Num() == NumVerts);
			const bool bHasRefXf = !bHasMultiZone && (OptionalRefTransforms != nullptr && OptionalRefTransforms->Num() == NumFrames);
			const bool bHasNormals = (OptionalNormals != nullptr && OptionalNormals->Num() == NumFrames);
			const bool bHasBustMask = (OptionalBustMask != nullptr && OptionalBustMask->Num() == NumVerts);
			const bool bHasTimes = (OptionalFrameTimesSec != nullptr && OptionalFrameTimesSec->Num() == NumFrames);
			const bool bHasValidVertMask = (OptionalValidVertMask != nullptr && OptionalValidVertMask->Num() == NumVerts);
			const bool bHasSkipFrameMask = (OptionalSkipCenterFrameMask != nullptr && OptionalSkipCenterFrameMask->Num() == NumFrames);

			// Precompute frame-0-relative rigid SE(3) motion deltas per zone (exact for any constant Scale3D)
			// with temporal shortest-arc quaternion alignment so all three zones share Identity orientation at f=0,
			// preventing static Pelvis-vs-Root bind-pose axis mixing and 180-deg single-frame antipode slerp flips!
			TArray<FMultiZoneFrameRef> ZoneRelDeltas;
			if (bHasMultiZone)
			{
				ZoneRelDeltas.SetNum(NumFrames);
				const FTransform& BaseUpper = (*OptionalMultiZoneRefs)[0].UpperTorsoXf;
				const FTransform& BasePelvis = (*OptionalMultiZoneRefs)[0].PelvisXf;
				const FTransform& BaseRoot = (*OptionalMultiZoneRefs)[0].RootXf;
				auto MakeRel = [](const FTransform& Cur, const FTransform& Base, const FQuat* PrevQ) -> FTransform
				{
					// Pure rigid SE(3) relative transform: DeltaR = CurR * BaseR^-1, DeltaT = CurT - DeltaR * BaseT
					// Avoids FTransform::Inverse() scale division so non-unit Scale3D never injects lever-arm drift!
					FQuat RelQ = (Cur.GetRotation() * Base.GetRotation().Inverse()).GetNormalized();
					if (PrevQ != nullptr)
					{
						RelQ.EnforceShortestArcWith(*PrevQ);
					}
					const FVector RelT = Cur.GetLocation() - RelQ.RotateVector(Base.GetLocation());
					return FTransform(RelQ, RelT, FVector::OneVector);
				};
				for (int32 f = 0; f < NumFrames; ++f)
				{
					const FMultiZoneFrameRef& Cur = (*OptionalMultiZoneRefs)[f];
					const FQuat PrevUQ = (f > 0) ? ZoneRelDeltas[f - 1].UpperTorsoXf.GetRotation() : FQuat::Identity;
					const FQuat PrevPQ = (f > 0) ? ZoneRelDeltas[f - 1].PelvisXf.GetRotation() : FQuat::Identity;
					const FQuat PrevRQ = (f > 0) ? ZoneRelDeltas[f - 1].RootXf.GetRotation() : FQuat::Identity;
					ZoneRelDeltas[f].UpperTorsoXf = MakeRel(Cur.UpperTorsoXf, BaseUpper, (f > 0) ? &PrevUQ : nullptr);
					ZoneRelDeltas[f].PelvisXf = MakeRel(Cur.PelvisXf, BasePelvis, (f > 0) ? &PrevPQ : nullptr);
					ZoneRelDeltas[f].RootXf = MakeRel(Cur.RootXf, BaseRoot, (f > 0) ? &PrevRQ : nullptr);
				}
			}

			auto EvalBlendedZoneRef = [&](int32 FrameIdx, int32 VertIdx) -> FTransform
			{
				const FMultiZoneFrameRef& MR = ZoneRelDeltas[FrameIdx];
				const FVertRefZoneBlend& B = (*OptionalVertRefBlend)[VertIdx];
				if (B.PelvisAlpha <= 1.0e-4f && B.RootAlpha <= 1.0e-4f) return MR.UpperTorsoXf;
				if (B.RootAlpha >= 1.0f - 1.0e-4f) return MR.RootXf;
				if (B.PelvisAlpha >= 1.0f - 1.0e-4f && B.RootAlpha <= 1.0e-4f) return MR.PelvisXf;
				FTransform Out = MR.UpperTorsoXf;
				if (B.PelvisAlpha > 1.0e-4f)
				{
					FQuat PelvQ = MR.PelvisXf.GetRotation();
					PelvQ.EnforceShortestArcWith(Out.GetRotation());
					Out.SetLocation(FMath::Lerp(Out.GetLocation(), MR.PelvisXf.GetLocation(), static_cast<double>(B.PelvisAlpha)));
					Out.SetRotation(FQuat::Slerp(Out.GetRotation(), PelvQ, static_cast<double>(B.PelvisAlpha)));
				}
				if (B.RootAlpha > 1.0e-4f)
				{
					FQuat RootQ = MR.RootXf.GetRotation();
					RootQ.EnforceShortestArcWith(Out.GetRotation());
					Out.SetLocation(FMath::Lerp(Out.GetLocation(), MR.RootXf.GetLocation(), static_cast<double>(B.RootAlpha)));
					Out.SetRotation(FQuat::Slerp(Out.GetRotation(), RootQ, static_cast<double>(B.RootAlpha)));
				}
				return Out;
			};

			// Transform every frame into rigid-motion-invariant local space (tracking per-vertex validity so
			// NaN / short frames are strictly skipped instead of teleporting to (0,0,0)!).
			TArray<TArray<FVector>> LocalFrames;
			TArray<TBitArray<>> LocalValid;
			LocalFrames.SetNum(NumFrames);
			LocalValid.SetNum(NumFrames);
			for (int32 f = 0; f < NumFrames; ++f)
			{
				const int32 CurN = FMath::Min(NumVerts, Frames[f].Num());
				LocalFrames[f].SetNumZeroed(NumVerts);
				LocalValid[f].Init(false, NumVerts);
				if (bHasMultiZone)
				{
					for (int32 v = 0; v < CurN; ++v)
					{
						if (bHasValidVertMask && !(*OptionalValidVertMask)[v]) continue;
						if (!Frames[f][v].ContainsNaN())
						{
							const FTransform RefXf = EvalBlendedZoneRef(f, v);
							LocalFrames[f][v] = RefXf.InverseTransformPositionNoScale(Frames[f][v]);
							LocalValid[f][v] = !LocalFrames[f][v].ContainsNaN();
						}
					}
				}
				else if (bHasRefXf)
				{
					const FTransform& RefXf = (*OptionalRefTransforms)[f];
					for (int32 v = 0; v < CurN; ++v)
					{
						if (bHasValidVertMask && !(*OptionalValidVertMask)[v]) continue;
						if (!Frames[f][v].ContainsNaN())
						{
							LocalFrames[f][v] = RefXf.InverseTransformPositionNoScale(Frames[f][v]);
							LocalValid[f][v] = !LocalFrames[f][v].ContainsNaN();
						}
					}
				}
				else
				{
					FVector Centroid = FVector::ZeroVector;
					int32 ValidCnt = 0;
					for (int32 v = 0; v < CurN; ++v)
					{
						if (bHasValidVertMask && !(*OptionalValidVertMask)[v]) continue;
						if (!Frames[f][v].ContainsNaN())
						{
							Centroid += Frames[f][v];
							++ValidCnt;
						}
					}
					if (ValidCnt > 0) Centroid /= static_cast<double>(ValidCnt);
					for (int32 v = 0; v < CurN; ++v)
					{
						if (bHasValidVertMask && !(*OptionalValidVertMask)[v]) continue;
						if (!Frames[f][v].ContainsNaN())
						{
							LocalFrames[f][v] = Frames[f][v] - Centroid;
							LocalValid[f][v] = !LocalFrames[f][v].ContainsNaN();
						}
					}
				}
			}

			TArray<float> AllVertRms;
			TArray<float> BustVertRms;
			TArray<float> BustNormalJittersDeg;
			AllVertRms.Reserve(NumVerts);
			BustVertRms.Reserve(NumVerts / 4 + 16);

			double GlobalSumSq = 0.0;
			int64 GlobalCount = 0;
			double BustSumSq = 0.0;
			int64 BustCount = 0;
			int64 BustSignFlipHits = 0;
			int64 BustSignFlipTrials = 0;
			const double MinStepCm = static_cast<double>(FMath::Max(MinJitterStepMm, 0.05f)) * 0.1;

			for (int32 v = 0; v < NumVerts; ++v)
			{
				if (bHasValidVertMask && !(*OptionalValidVertMask)[v]) continue;
				const bool bInBust = bHasBustMask ? (*OptionalBustMask)[v] : true;
				double VertSumSq = 0.0;
				int32 VertSamples = 0;

				for (int32 f = 1; f + 1 < NumFrames; ++f)
				{
					if (bHasSkipFrameMask && (*OptionalSkipCenterFrameMask)[f]) continue;
					if (!LocalValid[f - 1][v] || !LocalValid[f][v] || !LocalValid[f + 1][v]) continue;
					const FVector& PPrev = LocalFrames[f - 1][v];
					const FVector& PCur = LocalFrames[f][v];
					const FVector& PNext = LocalFrames[f + 1][v];
					if (PPrev.ContainsNaN() || PCur.ContainsNaN() || PNext.ContainsNaN()) continue;

					// Variable-dt-invariant linear-interpolation deviation:
					// P_interp = (1 - Alpha) * P[f-1] + Alpha * P[f+1], where Alpha = (t[f] - t[f-1]) / (t[f+1] - t[f-1]).
					// Evaluates to 0.000 mm for smooth constant-velocity motion EVEN across 1.75x PIE frame-time hitch spikes,
					// exact S mm for a 1-frame snap impulse S, and exact 2*A mm peak-to-peak excursion for +/-A mm ping-pong jitter!
					double Alpha = 0.5;
					if (bHasTimes)
					{
						const double Dt1 = (*OptionalFrameTimesSec)[f] - (*OptionalFrameTimesSec)[f - 1];
						const double Dt2 = (*OptionalFrameTimesSec)[f + 1] - (*OptionalFrameTimesSec)[f];
						if (Dt1 > 1.0e-6 && Dt2 > 1.0e-6)
						{
							Alpha = FMath::Clamp(Dt1 / (Dt1 + Dt2), 0.05, 0.95);
						}
					}
					const FVector V1 = PCur - PPrev;
					const FVector V2 = PNext - PCur;
					const FVector PInterp = FMath::Lerp(PPrev, PNext, Alpha);
					const FVector DevVec = PCur - PInterp;
					const float JitterMm = static_cast<float>(DevVec.Size() * 10.0);
					if (!FMath::IsFinite(JitterMm)) continue;

					VertSumSq += static_cast<double>(JitterMm) * static_cast<double>(JitterMm);
					++VertSamples;
					if (JitterMm > Stats.PerVertPeakSnapMm[v])
					{
						Stats.PerVertPeakSnapMm[v] = JitterMm;
						Stats.PerVertPeakFrame[v] = f;
					}
					GlobalSumSq += static_cast<double>(JitterMm) * static_cast<double>(JitterMm);
					++GlobalCount;
					Stats.GlobalPeakSnapMm = FMath::Max(Stats.GlobalPeakSnapMm, JitterMm);

					if (bInBust)
					{
						BustSumSq += static_cast<double>(JitterMm) * static_cast<double>(JitterMm);
						++BustCount;
						Stats.BustPeakSnapMm = FMath::Max(Stats.BustPeakSnapMm, JitterMm);
						Stats.FrameBustSnapMm[f] = FMath::Max(Stats.FrameBustSnapMm[f], JitterMm);

						const double L1 = V1.Size();
						const double L2 = V2.Size();
						if (L1 >= MinStepCm && L2 >= MinStepCm)
						{
							++BustSignFlipTrials;
							if (FVector::DotProduct(V1, V2) < -0.35 * L1 * L2)
							{
								++BustSignFlipHits;
							}
						}
					}

					if (bHasNormals && (*OptionalNormals)[f - 1].IsValidIndex(v) &&
						(*OptionalNormals)[f].IsValidIndex(v) && (*OptionalNormals)[f + 1].IsValidIndex(v))
					{
						FVector NPrev = (*OptionalNormals)[f - 1][v];
						FVector NCur = (*OptionalNormals)[f][v];
						FVector NNext = (*OptionalNormals)[f + 1][v];
						if (bHasMultiZone)
						{
							NPrev = EvalBlendedZoneRef(f - 1, v).InverseTransformVectorNoScale(NPrev);
							NCur = EvalBlendedZoneRef(f, v).InverseTransformVectorNoScale(NCur);
							NNext = EvalBlendedZoneRef(f + 1, v).InverseTransformVectorNoScale(NNext);
						}
						else if (bHasRefXf)
						{
							NPrev = (*OptionalRefTransforms)[f - 1].InverseTransformVectorNoScale(NPrev);
							NCur = (*OptionalRefTransforms)[f].InverseTransformVectorNoScale(NCur);
							NNext = (*OptionalRefTransforms)[f + 1].InverseTransformVectorNoScale(NNext);
						}
						NPrev = NPrev.GetSafeNormal();
						NCur = NCur.GetSafeNormal();
						NNext = NNext.GetSafeNormal();
						if (!NPrev.IsNearlyZero() && !NCur.IsNearlyZero() && !NNext.IsNearlyZero())
						{
							// Compare NCur against time-weighted linear blend so smooth rotation scores ~0 deg even across variable-dt hitches!
							const FVector MidN = FMath::Lerp(NPrev, NNext, Alpha).GetSafeNormal();
							if (!MidN.IsNearlyZero())
							{
								const float FlickerDeg = static_cast<float>(FMath::RadiansToDegrees(
									FMath::Acos(FMath::Clamp(FVector::DotProduct(NCur, MidN), -1.0, 1.0))));
								if (FMath::IsFinite(FlickerDeg))
								{
									Stats.PeakNormalDeg = FMath::Max(Stats.PeakNormalDeg, FlickerDeg);
									if (bInBust)
									{
										Stats.BustPeakNormalDeg = FMath::Max(Stats.BustPeakNormalDeg, FlickerDeg);
										BustNormalJittersDeg.Add(FlickerDeg);
									}
								}
							}
						}
					}
				}

				if (VertSamples > 0)
				{
					const float VRms = static_cast<float>(FMath::Sqrt(VertSumSq / static_cast<double>(VertSamples)));
					Stats.PerVertRmsMm[v] = VRms;
					AllVertRms.Add(VRms);
					if (bInBust) BustVertRms.Add(VRms);
				}
			}

			if (GlobalCount > 0)
			{
				Stats.GlobalRmsMm = static_cast<float>(FMath::Sqrt(GlobalSumSq / static_cast<double>(GlobalCount)));
			}
			if (BustCount > 0)
			{
				Stats.BustRmsMm = static_cast<float>(FMath::Sqrt(BustSumSq / static_cast<double>(BustCount)));
			}
			if (BustSignFlipTrials > 0)
			{
				Stats.BustSignFlipRate = static_cast<float>(static_cast<double>(BustSignFlipHits) / static_cast<double>(BustSignFlipTrials));
			}
			if (AllVertRms.Num() > 0)
			{
				AllVertRms.Sort();
				Stats.GlobalP95Mm = PercentileSorted(AllVertRms, 0.95f);
			}
			if (BustVertRms.Num() > 0)
			{
				BustVertRms.Sort();
				Stats.BustP95Mm = PercentileSorted(BustVertRms, 0.95f);
			}
			if (BustNormalJittersDeg.Num() > 0)
			{
				BustNormalJittersDeg.Sort();
				Stats.BustNormalP95Deg = PercentileSorted(BustNormalJittersDeg, 0.95f);
			}
			return Stats;
		}

		static void PopulateReportJson(FClothTemporalJitterReport& Report)
		{
			TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
			Root->SetBoolField(TEXT("passed"), Report.bPassed);
			Root->SetBoolField(TEXT("used_hardware_rhi"), Report.bUsedHardwareRhi);
			Root->SetBoolField(TEXT("stepped_live_cloth_simulation"), Report.bSteppedLiveClothSimulation);
			Root->SetBoolField(TEXT("read_post_deformer_gpu_vram"), Report.bReadPostDeformerGpuVram);
			AddPlayStepStatsToJson(*Root, Report.Play);
			Root->SetStringField(TEXT("body_target"), Report.BodyTargetName);
			Root->SetStringField(TEXT("garment_target"), Report.GarmentTargetName);
			Root->SetStringField(TEXT("animation_name"), Report.AnimationName);
			Root->SetStringField(TEXT("failure_code"), Report.FailureCode);
			TArray<TSharedPtr<FJsonValue>> CodesArr;
			for (const FString& C : Report.FailureCodes) CodesArr.Add(MakeShared<FJsonValueString>(C));
			Root->SetArrayField(TEXT("failure_codes"), CodesArr);
			Root->SetNumberField(TEXT("evaluated_frame_count"), Report.EvaluatedFrameCount);
			Root->SetNumberField(TEXT("audited_vertex_count"), Report.AuditedVertexCount);
			Root->SetNumberField(TEXT("bust_roi_vertex_count"), Report.BustRoiVertexCount);
			Root->SetNumberField(TEXT("applied_time_dilation"), Report.AppliedTimeDilation);
			Root->SetNumberField(TEXT("global_rms_jitter_mm"), Report.GlobalRmsJitterMm);
			Root->SetNumberField(TEXT("global_p95_jitter_mm"), Report.GlobalP95JitterMm);
			Root->SetNumberField(TEXT("global_peak_snap_mm"), Report.GlobalPeakSnapMm);
			Root->SetNumberField(TEXT("bust_rms_jitter_mm"), Report.BustRmsJitterMm);
			Root->SetNumberField(TEXT("bust_p95_jitter_mm"), Report.BustP95JitterMm);
			Root->SetNumberField(TEXT("bust_peak_snap_mm"), Report.BustPeakSnapMm);
			Root->SetNumberField(TEXT("bust_sign_flip_chatter_rate"), Report.BustSignFlipChatterRate);
			Root->SetNumberField(TEXT("body_bust_rms_jitter_mm"), Report.BodyBustRmsJitterMm);
			Root->SetNumberField(TEXT("body_bust_p95_jitter_mm"), Report.BodyBustP95JitterMm);
			Root->SetNumberField(TEXT("body_bust_peak_snap_mm"), Report.BodyBustPeakSnapMm);
			Root->SetNumberField(TEXT("body_bust_sign_flip_chatter_rate"), Report.BodyBustSignFlipChatterRate);
			Root->SetNumberField(TEXT("conversation_bust_pixel_shimmer_px"), Report.ConversationBustPixelShimmerPx);
			Root->SetNumberField(TEXT("bust_gpu_contact_toggle_count"), Report.BustGpuContactToggleCount);
			Root->SetNumberField(TEXT("pre_deformer_bust_rms_jitter_mm"), Report.PreDeformerBustRmsJitterMm);
			Root->SetNumberField(TEXT("pre_deformer_bust_peak_snap_mm"), Report.PreDeformerBustPeakSnapMm);
			Root->SetNumberField(TEXT("post_deformer_bust_rms_jitter_mm"), Report.PostDeformerBustRmsJitterMm);
			Root->SetNumberField(TEXT("post_deformer_bust_peak_snap_mm"), Report.PostDeformerBustPeakSnapMm);
			Root->SetNumberField(TEXT("gpu_deformer_added_jitter_mm"), Report.GpuDeformerAddedJitterMm);
			Root->SetStringField(TEXT("primary_jitter_source"), Report.PrimaryJitterSource);
			Root->SetStringField(TEXT("bust_primary_jitter_source"), Report.BustPrimaryJitterSource);
			Root->SetNumberField(TEXT("bust_normal_flicker_p95_deg"), Report.BustNormalFlickerP95Deg);
			Root->SetNumberField(TEXT("bust_peak_normal_flicker_deg"), Report.BustPeakNormalFlickerDeg);
			Root->SetNumberField(TEXT("peak_normal_flicker_deg"), Report.PeakNormalFlickerDeg);
			Root->SetStringField(TEXT("worst_jitter_region"), Report.WorstJitterRegion);
			{
				const FClothLowFreqWobbleStats& W = Report.LowFreqWobble;
				TSharedRef<FJsonObject> JW = MakeShared<FJsonObject>();
				JW->SetBoolField(TEXT("evaluated"), W.bEvaluated);
				JW->SetBoolField(TEXT("gate_applied"), W.bGateApplied);
				JW->SetStringField(TEXT("note"), W.Note);
				JW->SetNumberField(TEXT("window_sec"), W.WindowSec);
				JW->SetNumberField(TEXT("supported_vertex_count"), W.SupportedVertexCount);
				JW->SetNumberField(TEXT("hanging_vertex_count"), W.HangingVertexCount);
				JW->SetNumberField(TEXT("worst_normal_mm"), W.WorstNormalWobbleMm);
				JW->SetNumberField(TEXT("worst_tangential_mm"), W.WorstTangentialWobbleMm);
				JW->SetNumberField(TEXT("p95_normal_mm"), W.P95NormalWobbleMm);
				JW->SetNumberField(TEXT("p95_tangential_mm"), W.P95TangentialWobbleMm);
				JW->SetNumberField(TEXT("cpu_normal_mm"), W.CpuNormalWobbleMm);
				JW->SetNumberField(TEXT("cpu_tangential_mm"), W.CpuTangentialWobbleMm);
				JW->SetNumberField(TEXT("p95_drift_mm"), W.P95DriftMm);
				JW->SetNumberField(TEXT("p95_body_travel_mm"), W.P95BodyTravelMm);
				JW->SetStringField(TEXT("source"), W.Source);
				JW->SetStringField(TEXT("worst_location_bone"), W.WorstLocationBone);
				JW->SetNumberField(TEXT("worst_vertex_index"), W.WorstVertexIndex);
				JW->SetNumberField(TEXT("worst_x_cm"), W.WorstLocationCm.X);
				JW->SetNumberField(TEXT("worst_y_cm"), W.WorstLocationCm.Y);
				JW->SetNumberField(TEXT("worst_z_cm"), W.WorstLocationCm.Z);
				Root->SetObjectField(TEXT("low_freq_wobble"), JW);
			}
			TArray<TSharedPtr<FJsonValue>> OffArr;
			for (const FOpticsVertexOffender& Off : Report.TopOffenders)
			{
				TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
				O->SetNumberField(TEXT("vertex_index"), Off.VertexIndex);
				O->SetNumberField(TEXT("frame_index"), Off.FrameIndex);
				O->SetStringField(TEXT("issue_type"), Off.IssueType);
				O->SetStringField(TEXT("region"), Off.RegionName);
				O->SetNumberField(TEXT("severity_mm"), Off.SeverityMm);
				O->SetNumberField(TEXT("secondary_metric_mm"), Off.SecondaryMetricMm);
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

		static bool ComposeJitterStripPng(
			const FString& OutputPath,
			int32 PanelRes,
			const FClothTemporalJitterReport& Report,
			const TArray<FVector>& SamplePositions,
			const TArray<float>& PerVertRmsMm,
			const FIntrinsicCharacterFrame& Frame,
			float MaxScaleMm)
		{
			const int32 Res = FMath::Clamp(PanelRes, 192, 768);
			const int32 HeaderH = 30;
			const int32 FooterH = 44;
			const int32 CanvasW = Res * 4;
			const int32 CanvasH = HeaderH + Res + FooterH;
			TArray<FColor> Canvas;
			Canvas.Init(FColor(16, 19, 25, 255), CanvasW * CanvasH);
			for (int32 y = 0; y < HeaderH; ++y)
				for (int32 x = 0; x < CanvasW; ++x)
					Canvas[y * CanvasW + x] = FColor(26, 30, 38, 255);

			FBox Bounds(ForceInit);
			for (const FVector& P : SamplePositions)
			{
				if (!P.ContainsNaN()) Bounds += P;
			}
			const FVector Center = Bounds.IsValid ? Bounds.GetCenter() : Frame.Origin;
			const double HalfSpan = Bounds.IsValid ? FMath::Max(Bounds.GetExtent().GetMax() * 1.15, 20.0) : 60.0;
			const double PxPerCm = static_cast<double>(Res - 20) / (2.0 * HalfSpan);
			const float SafeScaleMm = FMath::Max(MaxScaleMm, 1.5f);

			auto PlotHeatmap = [&](int32 PanelIdx, bool bSideView)
			{
				const int32 X0 = PanelIdx * Res;
				const int32 CX = X0 + Res / 2;
				const int32 CY = HeaderH + Res / 2;
				const FVector HAxis = bSideView ? Frame.FwdAxis : Frame.LeftAxis;
				for (int32 v = 0; v < SamplePositions.Num(); ++v)
				{
					const FVector Rel = SamplePositions[v] - Center;
					if (Rel.ContainsNaN()) continue;
					const int32 PX = FMath::Clamp(CX + FMath::RoundToInt(FVector::DotProduct(Rel, HAxis) * PxPerCm), X0 + 3, X0 + Res - 4);
					const int32 PY = FMath::Clamp(CY - FMath::RoundToInt(FVector::DotProduct(Rel, Frame.UpAxis) * PxPerCm), HeaderH + 3, HeaderH + Res - 4);
					const float JMm = PerVertRmsMm.IsValidIndex(v) ? PerVertRmsMm[v] : 0.0f;
					const float T = FMath::Clamp(JMm / SafeScaleMm, 0.0f, 1.0f);
					FColor Col;
					if (T < 0.5f)
					{
						const float U = T * 2.0f;
						Col = FColor(
							static_cast<uint8>(FMath::Lerp(50.0f, 250.0f, U)),
							static_cast<uint8>(FMath::Lerp(145.0f, 225.0f, U)),
							static_cast<uint8>(FMath::Lerp(240.0f, 75.0f, U)),
							255);
					}
					else
					{
						const float U = (T - 0.5f) * 2.0f;
						Col = FColor(
							255,
							static_cast<uint8>(FMath::Lerp(225.0f, 52.0f, U)),
							static_cast<uint8>(FMath::Lerp(75.0f, 52.0f, U)),
							255);
					}
					for (int32 dy = -1; dy <= 1; ++dy)
						for (int32 dx = -1; dx <= 1; ++dx)
							Canvas[(PY + dy) * CanvasW + (PX + dx)] = Col;
				}
			};
			PlotHeatmap(0, false);
			PlotHeatmap(1, true);

			// Panel 3: Body vs CPU Pre-Deformer vs GPU Post-Deformer Attribution Bar Chart
			{
				const int32 X0 = Res * 2;
				const int32 Margin = 18;
				const int32 BarBaseY = HeaderH + Res - 36;
				const int32 MaxBarH = FMath::Max(Res - 88, 32);
				const float PeakBarVal = FMath::Max(
					FMath::Max3(Report.PreDeformerBustRmsJitterMm, Report.PostDeformerBustRmsJitterMm, SafeScaleMm),
					Report.BodyBustRmsJitterMm);
				auto DrawBar = [&](int32 Bx0, int32 Bx1, float ValMm, const FColor& Col, const FString& Lbl)
				{
					const int32 H = FMath::Clamp(FMath::RoundToInt((ValMm / PeakBarVal) * static_cast<float>(MaxBarH)), 2, MaxBarH);
					for (int32 y = BarBaseY - H; y <= BarBaseY; ++y)
						for (int32 x = Bx0; x <= Bx1; ++x)
							if (x >= X0 + 2 && x < X0 + Res - 2 && y >= HeaderH + 4 && y < HeaderH + Res - 4)
								Canvas[y * CanvasW + x] = Col;
					DrawBitmapText(Canvas, CanvasW, CanvasH, Lbl, Bx0, BarBaseY + 6, FColor(220, 228, 240, 255), 1);
					DrawBitmapText(Canvas, CanvasW, CanvasH, FString::Printf(TEXT("%.2f"), ValMm), Bx0, FMath::Max(HeaderH + 8, BarBaseY - H - 14), Col, 1);
				};
				const int32 BarW = FMath::Max((Res - Margin * 5) / 4, 16);
				DrawBar(X0 + Margin, X0 + Margin + BarW, Report.BodyBustRmsJitterMm, FColor(175, 130, 255, 255), TEXT("BODY"));
				DrawBar(X0 + Margin * 2 + BarW, X0 + Margin * 2 + BarW * 2, Report.PreDeformerBustRmsJitterMm, FColor(88, 195, 255, 255), TEXT("CPU"));
				DrawBar(X0 + Margin * 3 + BarW * 2, X0 + Margin * 3 + BarW * 3, Report.PostDeformerBustRmsJitterMm, FColor(255, 115, 88, 255), TEXT("GPU"));
				DrawBar(X0 + Margin * 4 + BarW * 3, X0 + Margin * 4 + BarW * 4, Report.GpuDeformerAddedJitterMm, FColor(255, 210, 80, 255), TEXT("DIFF"));
				DrawBitmapText(Canvas, CanvasW, CanvasH, FString::Printf(TEXT("SRC:%s TD:%.2fX"), *Report.PrimaryJitterSource, Report.AppliedTimeDilation), X0 + 10, HeaderH + 10, FColor(240, 244, 250, 255), 1);
			}

			// Panel 4: Frame-by-Frame Bust Snap Waveform (Cyan = CPU pre-deformer, Orange/Red = GPU rendered)
			{
				const int32 X0 = Res * 3;
				const int32 GX0 = X0 + 16;
				const int32 GX1 = X0 + Res - 14;
				const int32 GY0 = HeaderH + 22;
				const int32 GY1 = HeaderH + Res - 22;
				DrawRectOutline(Canvas, CanvasW, CanvasH, GX0, GY0, GX1, GY1, FColor(54, 62, 76, 255), 1);

				float MaxWave = FMath::Max(SafeScaleMm, 2.0f);
				for (float V : Report.FrameBustSnapTraceMm) MaxWave = FMath::Max(MaxWave, V);
				for (float V : Report.FramePreDeformerBustSnapTraceMm) MaxWave = FMath::Max(MaxWave, V);

				auto PlotTrace = [&](const TArray<float>& Trace, const FColor& Col)
				{
					if (Trace.Num() < 2) return;
					for (int32 i = 0; i + 1 < Trace.Num(); ++i)
					{
						const int32 PX0 = GX0 + FMath::RoundToInt((static_cast<float>(i) / static_cast<float>(Trace.Num() - 1)) * static_cast<float>(GX1 - GX0));
						const int32 PX1 = GX0 + FMath::RoundToInt((static_cast<float>(i + 1) / static_cast<float>(Trace.Num() - 1)) * static_cast<float>(GX1 - GX0));
						const int32 PY0 = GY1 - FMath::RoundToInt(FMath::Clamp(Trace[i] / MaxWave, 0.0f, 1.0f) * static_cast<float>(GY1 - GY0));
						const int32 PY1 = GY1 - FMath::RoundToInt(FMath::Clamp(Trace[i + 1] / MaxWave, 0.0f, 1.0f) * static_cast<float>(GY1 - GY0));
						DrawLineSegment(Canvas, CanvasW, CanvasH, PX0, PY0, PX1, PY1, Col, 2);
					}
				};
				PlotTrace(Report.FramePreDeformerBustSnapTraceMm, FColor(88, 195, 255, 255));
				PlotTrace(Report.FrameBustSnapTraceMm, FColor(255, 110, 75, 255));
				DrawBitmapText(Canvas, CanvasW, CanvasH, FString::Printf(TEXT("PEAK %.1fMM NFLICK %.1fDEG"), Report.BustPeakSnapMm, Report.BustNormalFlickerP95Deg), GX0 + 4, HeaderH + 6, FColor(225, 232, 242, 255), 1);
			}

			for (int32 p = 0; p < 4; ++p)
			{
				DrawRectOutline(Canvas, CanvasW, CanvasH, p * Res, HeaderH, (p + 1) * Res - 1, HeaderH + Res - 1, FColor(58, 66, 82, 255), 1);
			}
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("1: FRONT JITTER MAP"), 8, 8, FColor(240, 244, 250, 255), 1);
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("2: SIDE JITTER MAP"), Res + 8, 8, FColor(240, 244, 250, 255), 1);
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("3: CPU VS GPU ATTRIB"), Res * 2 + 8, 8, FColor(255, 215, 120, 255), 1);
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("4: BUST SNAP WAVEFORM"), Res * 3 + 8, 8, FColor(120, 235, 255, 255), 1);

			const FString Footer = FString::Printf(
				TEXT("CLOTH JITTER %s (%s) | BUST_RMS=%.2fMM(PEAK=%.2fMM) CPU=%.2fMM GPU=%.2fMM | FLIP=%.0f%% | NFLICK_P95=%.1fDEG | SRC=%s"),
				Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
				*Report.FailureCode,
				Report.BustRmsJitterMm,
				Report.BustPeakSnapMm,
				Report.PreDeformerBustRmsJitterMm,
				Report.PostDeformerBustRmsJitterMm,
				Report.BustSignFlipChatterRate * 100.0f,
				Report.BustNormalFlickerP95Deg,
				*Report.PrimaryJitterSource);
			DrawBitmapText(Canvas, CanvasW, CanvasH, Footer, 10, HeaderH + Res + 14,
				Report.bPassed ? FColor(84, 232, 136, 255) : FColor(255, 96, 96, 255), 1);

			const FString FullPath = FPaths::ConvertRelativePathToFull(OutputPath);
			IFileManager::Get().MakeDirectory(*FPaths::GetPath(FullPath), true);
			return SaveColorBufferToPng(FullPath, CanvasW, CanvasH, Canvas);
		}
	}

	namespace ClothTemporalJitterInternal
	{
		static FClothTemporalJitterReport EvaluateClothTemporalJitterInternal(
			const TArray<TArray<FVector>>& RenderedFramePositions,
			const TArray<TArray<FVector>>* OptionalRenderedFrameNormals,
			const TArray<TArray<FVector>>* OptionalPreDeformerCpuPositions,
			const TArray<FTransform>* OptionalFrameReferenceTransforms,
			const TBitArray<>* OptionalBustRoiMask,
			const FClothTemporalJitterConfig& Config,
			const TArray<double>* OptionalFrameTimesSec,
			const TBitArray<>* OptionalValidVertMask,
			const TBitArray<>* OptionalSkipCenterFrameMask,
			const TArray<FMultiZoneFrameRef>* OptionalMultiZoneRefs,
			const TArray<FVertRefZoneBlend>* OptionalVertRefBlend,
			const TArray<TArray<FVector>>* OptionalBodyBustPositions,
			const TBitArray<>* OptionalBodyBustMask,
			const TBitArray<>* OptionalBodyValidVertMask,
			const FIntrinsicCharacterFrame* OptionalCharFrame,
			const FAnatomicalBustRegion* OptionalBustRegion,
			FSequenceJitterStats* OutPostStats = nullptr)
		{
			FClothTemporalJitterReport Report;
			Report.AppliedTimeDilation = FMath::Clamp(Config.TimeDilation, 0.02f, 2.0f);
			if (RenderedFramePositions.Num() < 3 || RenderedFramePositions[0].Num() == 0)
			{
				Report.FailureCode = TEXT("JITTER_INVALID_INPUT");
				Report.FailureCodes.Add(TEXT("JITTER_INVALID_INPUT"));
				Report.SummaryLog = TEXT("[AgentDataOptics — ClothTemporalJitter] FAIL (JITTER_INVALID_INPUT): Requires >= 3 frames with >= 1 vertex.");
				PopulateReportJson(Report);
				return Report;
			}

			Report.EvaluatedFrameCount = RenderedFramePositions.Num();
			Report.AuditedVertexCount = RenderedFramePositions[0].Num();
			if (OptionalBustRoiMask && OptionalBustRoiMask->Num() == Report.AuditedVertexCount)
			{
				for (int32 v = 0; v < Report.AuditedVertexCount; ++v)
				{
					if ((*OptionalBustRoiMask)[v] &&
						(!OptionalValidVertMask || !OptionalValidVertMask->IsValidIndex(v) || (*OptionalValidVertMask)[v]))
					{
						++Report.BustRoiVertexCount;
					}
				}
			}
			else
			{
				Report.BustRoiVertexCount = Report.AuditedVertexCount;
			}

			const FSequenceJitterStats PostStats = ComputeSequenceJitter(
				RenderedFramePositions,
				OptionalRenderedFrameNormals,
				OptionalFrameReferenceTransforms,
				OptionalBustRoiMask,
				Config.MinJitterStepMm,
				OptionalFrameTimesSec,
				OptionalValidVertMask,
				OptionalSkipCenterFrameMask,
				OptionalMultiZoneRefs,
				OptionalVertRefBlend);
			if (OutPostStats) *OutPostStats = PostStats;

			Report.GlobalRmsJitterMm = PostStats.GlobalRmsMm;
			Report.GlobalP95JitterMm = PostStats.GlobalP95Mm;
			Report.GlobalPeakSnapMm = PostStats.GlobalPeakSnapMm;
			Report.BustRmsJitterMm = PostStats.BustRmsMm;
			Report.BustP95JitterMm = PostStats.BustP95Mm;
			Report.BustPeakSnapMm = PostStats.BustPeakSnapMm;
			Report.BustSignFlipChatterRate = PostStats.BustSignFlipRate;
			Report.PostDeformerBustRmsJitterMm = PostStats.BustRmsMm;
			Report.PostDeformerBustPeakSnapMm = PostStats.BustPeakSnapMm;
			Report.BustNormalFlickerP95Deg = PostStats.BustNormalP95Deg;
			Report.BustPeakNormalFlickerDeg = PostStats.BustPeakNormalDeg;
			Report.PeakNormalFlickerDeg = PostStats.PeakNormalDeg;
			Report.ConversationBustPixelShimmerPx = ComputeConversationPixelShimmerPx(Report.BustP95JitterMm, Config);
			Report.FrameBustSnapTraceMm = PostStats.FrameBustSnapMm;

			bool bHasPreCpu = false;
			FSequenceJitterStats PreStatsStorage;
			float PreGlobalRmsMm = 0.0f;
			float PreGlobalPeakMm = 0.0f;
			if (OptionalPreDeformerCpuPositions && OptionalPreDeformerCpuPositions->Num() == RenderedFramePositions.Num() &&
				(*OptionalPreDeformerCpuPositions)[0].Num() > 0)
			{
				const bool bCpuMatchesCount = ((*OptionalPreDeformerCpuPositions)[0].Num() == RenderedFramePositions[0].Num());
				const TBitArray<>* CpuMask = (OptionalBustRoiMask && bCpuMatchesCount) ? OptionalBustRoiMask : nullptr;
				const TBitArray<>* CpuValidMask = (OptionalValidVertMask && bCpuMatchesCount) ? OptionalValidVertMask : nullptr;
				const TArray<FVertRefZoneBlend>* CpuZoneBlend = (OptionalVertRefBlend && bCpuMatchesCount) ? OptionalVertRefBlend : nullptr;
				PreStatsStorage = ComputeSequenceJitter(
					*OptionalPreDeformerCpuPositions,
					nullptr,
					OptionalFrameReferenceTransforms,
					CpuMask,
					Config.MinJitterStepMm,
					OptionalFrameTimesSec,
					CpuValidMask,
					OptionalSkipCenterFrameMask,
					(CpuZoneBlend != nullptr) ? OptionalMultiZoneRefs : nullptr,
					CpuZoneBlend);
				Report.PreDeformerBustRmsJitterMm = PreStatsStorage.BustRmsMm;
				Report.PreDeformerBustPeakSnapMm = PreStatsStorage.BustPeakSnapMm;
				PreGlobalRmsMm = PreStatsStorage.GlobalRmsMm;
				PreGlobalPeakMm = PreStatsStorage.GlobalPeakSnapMm;
				Report.FramePreDeformerBustSnapTraceMm = PreStatsStorage.FrameBustSnapMm;
				Report.GpuDeformerAddedJitterMm = FMath::Max(0.0f, Report.PostDeformerBustRmsJitterMm - Report.PreDeformerBustRmsJitterMm);
				const int32 TraceN = FMath::Min(Report.FrameBustSnapTraceMm.Num(), Report.FramePreDeformerBustSnapTraceMm.Num());
				for (int32 f = 1; f + 1 < TraceN; ++f)
				{
					const float AddedF = FMath::Max(0.0f, Report.FrameBustSnapTraceMm[f] - Report.FramePreDeformerBustSnapTraceMm[f]);
					if (AddedF >= 1.0f) ++Report.BustGpuContactToggleCount;
				}
				bHasPreCpu = true;
			}

			// Simultaneous bare-body bust ROI temporal jitter (always evaluated in UpperTorsoXf so bare SBP
			// breast oscillation is cleanly separated from CPU Chaos Cloth solver vs GPU MeshDeformer jitter!).
			bool bHasBodyBust = false;
			if (OptionalBodyBustPositions && OptionalBodyBustPositions->Num() == RenderedFramePositions.Num() &&
				(*OptionalBodyBustPositions)[0].Num() > 0)
			{
				TArray<FTransform> UpperTorsoOnlyRefs;
				const TArray<FTransform>* BodyRefPtr = OptionalFrameReferenceTransforms;
				if (OptionalMultiZoneRefs && OptionalMultiZoneRefs->Num() == RenderedFramePositions.Num())
				{
					UpperTorsoOnlyRefs.Reserve(OptionalMultiZoneRefs->Num());
					for (const FMultiZoneFrameRef& MR : *OptionalMultiZoneRefs)
					{
						UpperTorsoOnlyRefs.Add(MR.UpperTorsoXf);
					}
					BodyRefPtr = &UpperTorsoOnlyRefs;
				}
				const FSequenceJitterStats BodyStats = ComputeSequenceJitter(
					*OptionalBodyBustPositions,
					nullptr,
					BodyRefPtr,
					OptionalBodyBustMask,
					Config.MinJitterStepMm,
					OptionalFrameTimesSec,
					OptionalBodyValidVertMask,
					OptionalSkipCenterFrameMask);
				Report.BodyBustRmsJitterMm = BodyStats.BustRmsMm;
				Report.BodyBustP95JitterMm = BodyStats.BustP95Mm;
				Report.BodyBustPeakSnapMm = BodyStats.BustPeakSnapMm;
				Report.BodyBustSignFlipChatterRate = BodyStats.BustSignFlipRate;
				bHasBodyBust = true;
			}

			const float GlobalRmsLimit = Config.MaxAllowedGlobalRmsJitterMm;
			const float GlobalPeakLimit = Config.MaxAllowedGlobalPeakSnapMm;
			const float GlobalP95Floor = Config.MaxAllowedGlobalP95ForPeakGateMm;

			const bool bBustRmsFail = (Config.MaxAllowedBustRmsJitterMm > 0.0f && Report.BustRmsJitterMm > Config.MaxAllowedBustRmsJitterMm);
			const bool bGlobalRmsFail = (GlobalRmsLimit > 0.0f && Report.GlobalRmsJitterMm > GlobalRmsLimit);
			const bool bGlobalPeakFail = (GlobalPeakLimit > 0.0f &&
				Report.GlobalPeakSnapMm > GlobalPeakLimit &&
				(GlobalP95Floor <= 0.0f || Report.GlobalP95JitterMm > GlobalP95Floor));
			const bool bBustPeakFail = (Config.MaxAllowedPeakFrameSnapMm > 0.0f && Report.BustPeakSnapMm > Config.MaxAllowedPeakFrameSnapMm);
			const bool bPeakSnapFail = (bBustPeakFail || bGlobalPeakFail);
			const bool bConversationBustFail = Config.bEnableConversationDistanceGate && (
				(Config.MaxAllowedConversationBustRmsMm > 0.0f && Report.BustRmsJitterMm > Config.MaxAllowedConversationBustRmsMm) ||
				(Config.MaxAllowedConversationPixelShimmerPx > 0.0f && Report.ConversationBustPixelShimmerPx > Config.MaxAllowedConversationPixelShimmerPx));
			const bool bNormalFlickerFail = (Config.MaxAllowedNormalFlickerP95Deg > 0.0f && Report.BustNormalFlickerP95Deg > Config.MaxAllowedNormalFlickerP95Deg);

			const float RmsDeltaThresh = FMath::Max(0.45f, Config.MaxAllowedBustRmsJitterMm * 0.35f);
			const float PeakDeltaThresh = FMath::Max(1.2f, Config.MaxAllowedPeakFrameSnapMm * 0.35f);
			const bool bCpuBustJittersForBodyAttr = bHasPreCpu && (
				(Config.MaxAllowedBustRmsJitterMm > 0.0f && Report.PreDeformerBustRmsJitterMm > Config.MaxAllowedBustRmsJitterMm) ||
				(Config.MaxAllowedPeakFrameSnapMm > 0.0f && Report.PreDeformerBustPeakSnapMm > Config.MaxAllowedPeakFrameSnapMm) ||
				(Config.bEnableConversationDistanceGate && Config.MaxAllowedConversationBustRmsMm > 0.0f &&
					Report.PreDeformerBustRmsJitterMm > Config.MaxAllowedConversationBustRmsMm));
			// When pre-deformer CPU cloth itself is jittering, compare bare-body bust oscillation against pre-deformer
			// CPU cloth jitter so a superimposed GPU deformer spike cannot dilute the body-to-cloth correlation ratio;
			// otherwise (no CPU readback or CPU cloth calm), compare against final rendered bust jitter.
			const float BodyRefBustRmsMm = bCpuBustJittersForBodyAttr ? Report.PreDeformerBustRmsJitterMm : Report.BustRmsJitterMm;
			const float BodyRefBustPeakMm = bCpuBustJittersForBodyAttr ? Report.PreDeformerBustPeakSnapMm : Report.BustPeakSnapMm;
			const bool bBodyBustDrivesJitter = bHasBodyBust && (
				(Report.BodyBustRmsJitterMm >= FMath::Max(0.35f, BodyRefBustRmsMm * 0.55f)) ||
				(Report.BodyBustPeakSnapMm >= FMath::Max(1.2f, BodyRefBustPeakMm * 0.55f) && Report.BodyBustRmsJitterMm >= 0.25f));

			// Compute bust-only attribution cleanly (isolated from unrelated hem/wrist global spikes!)
			const bool bAnyBustJitter = (bBustRmsFail || bBustPeakFail || bConversationBustFail);
			if (bAnyBustJitter)
			{
				if (!bHasPreCpu)
				{
					Report.BustPrimaryJitterSource = bBodyBustDrivesJitter ? TEXT("BodyDriven") : TEXT("Unknown");
				}
				else
				{
					const bool bCpuBustJitters =
						(Config.MaxAllowedBustRmsJitterMm > 0.0f && Report.PreDeformerBustRmsJitterMm > Config.MaxAllowedBustRmsJitterMm) ||
						(Config.MaxAllowedPeakFrameSnapMm > 0.0f && Report.PreDeformerBustPeakSnapMm > Config.MaxAllowedPeakFrameSnapMm) ||
						(Config.bEnableConversationDistanceGate && Config.MaxAllowedConversationBustRmsMm > 0.0f &&
							Report.PreDeformerBustRmsJitterMm > Config.MaxAllowedConversationBustRmsMm);
					const float BustPeakAdded = FMath::Max(0.0f, Report.PostDeformerBustPeakSnapMm - Report.PreDeformerBustPeakSnapMm);
					const bool bGpuBustAdded =
						(Report.GpuDeformerAddedJitterMm >= RmsDeltaThresh) ||
						(BustPeakAdded >= PeakDeltaThresh) ||
						(bConversationBustFail && Report.GpuDeformerAddedJitterMm >= FMath::Max(0.20f, Config.MaxAllowedConversationBustRmsMm * 0.35f));
					if (bBodyBustDrivesJitter && !bGpuBustAdded) Report.BustPrimaryJitterSource = TEXT("BodyDriven");
					else if (bBodyBustDrivesJitter && bGpuBustAdded) Report.BustPrimaryJitterSource = TEXT("BodyAndGpu");
					else if (bGpuBustAdded && !bCpuBustJitters) Report.BustPrimaryJitterSource = TEXT("GpuDeformer");
					else if (bGpuBustAdded && bCpuBustJitters) Report.BustPrimaryJitterSource = TEXT("BothCpuAndGpu");
					else Report.BustPrimaryJitterSource = TEXT("CpuClothSolver");
				}
			}

			const bool bAnyPositionalJitter = (bBustRmsFail || bGlobalRmsFail || bPeakSnapFail);
			if (bAnyPositionalJitter)
			{
				if (!bHasPreCpu)
				{
					if (bBodyBustDrivesJitter && (bBustRmsFail || bBustPeakFail))
					{
						Report.PrimaryJitterSource = TEXT("BodyDriven");
						Report.FailureCodes.AddUnique(TEXT("CLOTH_BODY_TISSUE_DRIVEN_JITTER"));
					}
					else
					{
						Report.PrimaryJitterSource = TEXT("Unknown");
						Report.FailureCodes.AddUnique(TEXT("CLOTH_UNATTRIBUTED_TEMPORAL_JITTER"));
					}
				}
				else
				{
					const bool bCpuBustJitters =
						(Config.MaxAllowedBustRmsJitterMm > 0.0f && Report.PreDeformerBustRmsJitterMm > Config.MaxAllowedBustRmsJitterMm) ||
						(Config.MaxAllowedPeakFrameSnapMm > 0.0f && Report.PreDeformerBustPeakSnapMm > Config.MaxAllowedPeakFrameSnapMm);
					const bool bCpuGlobalJitters =
						(GlobalRmsLimit > 0.0f && PreGlobalRmsMm > GlobalRmsLimit) ||
						(GlobalPeakLimit > 0.0f && PreGlobalPeakMm > GlobalPeakLimit);
					const bool bCpuItselfJitters = bCpuBustJitters || bCpuGlobalJitters;

					const float GlobalGpuAddedRmsMm = FMath::Max(0.0f, Report.GlobalRmsJitterMm - PreGlobalRmsMm);
					const float GlobalGpuAddedPeakMm = FMath::Max(0.0f, Report.GlobalPeakSnapMm - PreGlobalPeakMm);
					const bool bBustGpuAdded =
						(Report.GpuDeformerAddedJitterMm >= RmsDeltaThresh) ||
						((Report.PostDeformerBustPeakSnapMm - Report.PreDeformerBustPeakSnapMm) >= PeakDeltaThresh);
					const bool bGlobalGpuAdded =
						(GlobalGpuAddedRmsMm >= RmsDeltaThresh * 1.5f) ||
						(bGlobalPeakFail && GlobalGpuAddedPeakMm >= PeakDeltaThresh * 1.5f && GlobalGpuAddedRmsMm >= 0.30f);
					const bool bGpuAddedMajorJitter = bBustGpuAdded || bGlobalGpuAdded;

					if (bBodyBustDrivesJitter && (bBustRmsFail || bBustPeakFail) && !bGpuAddedMajorJitter)
					{
						Report.PrimaryJitterSource = TEXT("BodyDriven");
						Report.FailureCodes.AddUnique(TEXT("CLOTH_BODY_TISSUE_DRIVEN_JITTER"));
					}
					else if (bBodyBustDrivesJitter && (bBustRmsFail || bBustPeakFail) && bGpuAddedMajorJitter)
					{
						Report.PrimaryJitterSource = TEXT("BodyAndGpu");
						Report.FailureCodes.AddUnique(TEXT("CLOTH_BODY_TISSUE_DRIVEN_JITTER"));
						Report.FailureCodes.AddUnique(TEXT("CLOTH_GPU_DEFORMER_TEMPORAL_JITTER"));
					}
					else if (bGpuAddedMajorJitter && !bCpuItselfJitters)
					{
						Report.PrimaryJitterSource = TEXT("GpuDeformer");
						Report.FailureCodes.AddUnique(TEXT("CLOTH_GPU_DEFORMER_TEMPORAL_JITTER"));
					}
					else if (bGpuAddedMajorJitter && bCpuItselfJitters)
					{
						Report.PrimaryJitterSource = TEXT("BothCpuAndGpu");
						if (Report.PreDeformerBustRmsJitterMm > Report.GpuDeformerAddedJitterMm * 3.0f && !bBustGpuAdded)
						{
							Report.FailureCodes.AddUnique(TEXT("CLOTH_CPU_SOLVER_TEMPORAL_JITTER"));
							Report.FailureCodes.AddUnique(TEXT("CLOTH_GPU_DEFORMER_TEMPORAL_JITTER"));
						}
						else
						{
							Report.FailureCodes.AddUnique(TEXT("CLOTH_GPU_DEFORMER_TEMPORAL_JITTER"));
							Report.FailureCodes.AddUnique(TEXT("CLOTH_CPU_SOLVER_TEMPORAL_JITTER"));
						}
					}
					else
					{
						Report.PrimaryJitterSource = TEXT("CpuClothSolver");
						Report.FailureCodes.AddUnique(TEXT("CLOTH_CPU_SOLVER_TEMPORAL_JITTER"));
					}
				}
			}

			if (bConversationBustFail)
			{
				if (Report.PrimaryJitterSource == TEXT("None"))
				{
					Report.PrimaryJitterSource = Report.BustPrimaryJitterSource;
				}
				if (bBodyBustDrivesJitter &&
					(Report.BustPrimaryJitterSource == TEXT("BodyDriven") || Report.BustPrimaryJitterSource == TEXT("BodyAndGpu")))
				{
					Report.FailureCodes.AddUnique(TEXT("CLOTH_BODY_TISSUE_DRIVEN_JITTER"));
				}
				Report.FailureCodes.AddUnique(TEXT("CLOTH_CONVERSATION_DISTANCE_BUST_JITTER"));
			}

			if (bNormalFlickerFail)
			{
				if (Report.PrimaryJitterSource == TEXT("None"))
				{
					Report.PrimaryJitterSource = TEXT("ShadingNormals");
				}
				Report.FailureCodes.AddUnique(TEXT("CLOTH_SHADING_NORMAL_FLICKER_JITTER"));
			}

			const bool bAnyBustGateFailed = (bBustRmsFail || bBustPeakFail || bConversationBustFail);
			PopulateTopJitterOffenders(
				Report, RenderedFramePositions, PostStats, bHasPreCpu ? &PreStatsStorage : nullptr,
				OptionalBustRoiMask, OptionalCharFrame, OptionalBustRegion, bAnyBustGateFailed);

			Report.bPassed = (Report.FailureCodes.Num() == 0);
			Report.FailureCode = Report.bPassed ? TEXT("NONE") : Report.FailureCodes[0];
			return Report;
		}
	} // namespace ClothTemporalJitterInternal

	FClothLowFreqWobbleStats EvaluateClothLowFreqWobbleFromFrames(
		const TArray<TArray<FVector>>& RenderedFramePositions,
		const TArray<TArray<FVector>>* OptionalPreDeformerCpuPositions,
		const TArray<TArray<FVector>>& BodyFramePositions,
		const TArray<uint32>& BodyIndices,
		const TArray<double>& FrameTimesSec,
		const FClothTemporalJitterConfig& Config,
		const TBitArray<>* OptionalGarmentValidMask,
		const TBitArray<>* OptionalBodyValidMask,
		int32 StartFrame,
		const TBitArray<>* OptionalLoopWrapFrames)
	{
		// Half width of the smoothing window. A 0.125 s box average removes frame-rate buzz (already covered by the
		// 2nd-difference gates) and keeps ~94% of a 1.5 Hz wobble and ~64% of a 4 Hz one.
		constexpr double HalfBoxSec = 0.0625;
		constexpr double MinUsableWindowSec = 1.0;
		constexpr double PatchCellCm = 5.0;
		constexpr int32 MinPatchVerts = 6;

		FClothLowFreqWobbleStats Out;
		const int32 NumFrames = RenderedFramePositions.Num();
		int32 F0 = FMath::Max(0, StartFrame);
		if (BodyFramePositions.Num() != NumFrames || FrameTimesSec.Num() != NumFrames || NumFrames - F0 < 8 || BodyIndices.Num() < 3)
		{
			Out.Note = TEXT("Needs at least 8 frames with matching body geometry and frame times.");
			return Out;
		}
		const int32 NumG = RenderedFramePositions[F0].Num();
		const int32 NumB = BodyFramePositions[F0].Num();
		for (int32 f = F0; f < NumFrames; ++f)
		{
			if (RenderedFramePositions[f].Num() != NumG || BodyFramePositions[f].Num() != NumB)
			{
				Out.Note = TEXT("Vertex counts changed between frames.");
				return Out;
			}
		}

		// An animation loop whose last pose does not match its first makes the skin jump, and the cloth then swings to catch up.
		// That is not idle wobble, so keep only the longest stretch free of jumps and of the settling after them.
		// Loop seams where the skin moves smoothly are left in.
		int32 FEnd = NumFrames;
		bool bCutAtLoopJump = false;
		if (OptionalLoopWrapFrames && OptionalLoopWrapFrames->Num() == NumFrames)
		{
			constexpr double SettleSec = 0.5;
			constexpr double MinJumpCm = 0.05;
			const int32 Stride = FMath::Max(1, NumB / 2000);
			auto SkinStepCm = [&](int32 f) -> double
			{
				TArray<double> Steps;
				if (f < 1 || f >= NumFrames || BodyFramePositions[f - 1].Num() != NumB || BodyFramePositions[f].Num() != NumB) return 0.0;
				for (int32 v = 0; v < NumB; v += Stride)
				{
					const double D = (BodyFramePositions[f][v] - BodyFramePositions[f - 1][v]).Size();
					if (FMath::IsFinite(D)) Steps.Add(D);
				}
				if (Steps.Num() == 0) return 0.0;
				Steps.Sort();
				return Steps[(Steps.Num() - 1) * 95 / 100];
			};
			auto SkinSpeed = [&](int32 f) -> double
			{
				const double Dt = (f >= 1 && f < NumFrames) ? (FrameTimesSec[f] - FrameTimesSec[f - 1]) : 0.0;
				return (Dt > 1.0e-6) ? (SkinStepCm(f) / Dt) : 0.0;
			};
			int32 SegStart = F0;
			int32 BestStart = F0;
			int32 BestEnd = F0;
			auto CloseSegment = [&](int32 End)
			{
				if (End > SegStart && (BestEnd <= BestStart || FrameTimesSec[End - 1] - FrameTimesSec[SegStart] > FrameTimesSec[BestEnd - 1] - FrameTimesSec[BestStart]))
				{
					BestStart = SegStart;
					BestEnd = End;
				}
			};
			for (int32 f = 1; f < NumFrames; ++f)
			{
				// A jump just before the window still leaves the cloth swinging inside it.
				if (!(*OptionalLoopWrapFrames)[f] || (f < F0 && FrameTimesSec[F0] - FrameTimesSec[f] >= SettleSec)) continue;
				const double Dt = FrameTimesSec[f] - FrameTimesSec[f - 1];
				const double Smooth = FMath::Max(SkinSpeed(f - 1), SkinSpeed(f + 1)) * FMath::Max(Dt, 0.0);
				if (SkinStepCm(f) <= 2.0 * Smooth + MinJumpCm) continue;
				bCutAtLoopJump = true;
				CloseSegment(f);
				int32 Next = f;
				while (Next < NumFrames && FrameTimesSec[Next] - FrameTimesSec[f] < SettleSec) ++Next;
				SegStart = FMath::Max(SegStart, Next);
			}
			CloseSegment(NumFrames);
			if (BestEnd <= BestStart)
			{
				Out.Note = TEXT("The animation jumps where it loops and left no settled stretch to measure. Use a longer or seamless idle clip.");
				return Out;
			}
			F0 = BestStart;
			FEnd = BestEnd;
		}

		// Smoothed sample centers: only frames with a full averaging box on both sides.
		struct FBoxRange { int32 Center = 0; int32 Lo = 0; int32 Hi = 0; };
		TArray<FBoxRange> Boxes;
		const double T0 = FrameTimesSec[F0];
		const double T1 = FrameTimesSec[FEnd - 1];
		for (int32 f = F0; f < FEnd; ++f)
		{
			const double T = FrameTimesSec[f];
			if (T - T0 < HalfBoxSec || T1 - T < HalfBoxSec) continue;
			FBoxRange B;
			B.Center = f;
			B.Lo = f;
			B.Hi = f;
			while (B.Lo > F0 && T - FrameTimesSec[B.Lo - 1] <= HalfBoxSec) --B.Lo;
			while (B.Hi + 1 < FEnd && FrameTimesSec[B.Hi + 1] - T <= HalfBoxSec) ++B.Hi;
			Boxes.Add(B);
		}
		if (Boxes.Num() >= 2)
		{
			Out.WindowSec = static_cast<float>(FrameTimesSec[Boxes.Last().Center] - FrameTimesSec[Boxes[0].Center]);
		}
		if (Boxes.Num() < 6 || Out.WindowSec < static_cast<float>(MinUsableWindowSec))
		{
			Out.Note = FString::Printf(TEXT("Captured window %.2fs is too short; slow wobble needs at least %.1fs.%s"), Out.WindowSec, MinUsableWindowSec,
				bCutAtLoopJump ? TEXT(" The animation jumps where it loops, so use a longer or seamless idle clip.") : TEXT(""));
			return Out;
		}

		// Tie each cloth vertex to its nearest skin triangle at the start of the window.
		const TArray<FVector>& Body0 = BodyFramePositions[F0];
		const TArray<FVector>& Garm0 = RenderedFramePositions[F0];
		const double SearchCm = FMath::Max(static_cast<double>(Config.LowFreqContactGapMm), 1.0) * 0.1;
		const double GridCm = FMath::Max(SearchCm, 2.0);
		auto CellOf = [GridCm](const FVector& P) -> FIntVector
		{
			return FIntVector(FMath::FloorToInt32(P.X / GridCm), FMath::FloorToInt32(P.Y / GridCm), FMath::FloorToInt32(P.Z / GridCm));
		};
		auto BodyVertOk = [&](int32 v) -> bool
		{
			return Body0.IsValidIndex(v) && !Body0[v].ContainsNaN() &&
				(!OptionalBodyValidMask || !OptionalBodyValidMask->IsValidIndex(v) || (*OptionalBodyValidMask)[v]);
		};
		TMap<FIntVector, TArray<int32>> TriCells;
		for (int32 t = 0; t + 2 < BodyIndices.Num(); t += 3)
		{
			const int32 I0 = static_cast<int32>(BodyIndices[t]);
			const int32 I1 = static_cast<int32>(BodyIndices[t + 1]);
			const int32 I2 = static_cast<int32>(BodyIndices[t + 2]);
			if (!BodyVertOk(I0) || !BodyVertOk(I1) || !BodyVertOk(I2)) continue;
			if (FVector::CrossProduct(Body0[I1] - Body0[I0], Body0[I2] - Body0[I0]).Size() < 1.0e-6) continue;
			const FBox Box = FBox(ForceInit) + Body0[I0] + Body0[I1] + Body0[I2];
			const FIntVector Lo = CellOf(Box.Min);
			const FIntVector Hi = CellOf(Box.Max);
			if (Hi.X - Lo.X > 32 || Hi.Y - Lo.Y > 32 || Hi.Z - Lo.Z > 32) continue;
			for (int32 z = Lo.Z; z <= Hi.Z; ++z)
				for (int32 y = Lo.Y; y <= Hi.Y; ++y)
					for (int32 x = Lo.X; x <= Hi.X; ++x)
						TriCells.FindOrAdd(FIntVector(x, y, z)).Add(t);
		}

		struct FAnchor { int32 GarmVert = 0; int32 I0 = 0; int32 I1 = 0; int32 I2 = 0; double W0 = 0.0; double W1 = 0.0; double W2 = 0.0; };
		TArray<FAnchor> Anchors;
		for (int32 v = 0; v < NumG; ++v)
		{
			if (OptionalGarmentValidMask && OptionalGarmentValidMask->IsValidIndex(v) && !(*OptionalGarmentValidMask)[v]) continue;
			const FVector& P = Garm0[v];
			if (P.ContainsNaN()) continue;
			double BestDistSq = SearchCm * SearchCm;
			int32 BestTri = INDEX_NONE;
			FVector BestCP = FVector::ZeroVector;
			const FIntVector C = CellOf(P);
			for (int32 dz = -1; dz <= 1; ++dz)
				for (int32 dy = -1; dy <= 1; ++dy)
					for (int32 dx = -1; dx <= 1; ++dx)
					{
						const TArray<int32>* Bucket = TriCells.Find(FIntVector(C.X + dx, C.Y + dy, C.Z + dz));
						if (!Bucket) continue;
						for (int32 t : *Bucket)
						{
							const FVector CP = ClosestPointOnTriangle3D(P,
								Body0[static_cast<int32>(BodyIndices[t])],
								Body0[static_cast<int32>(BodyIndices[t + 1])],
								Body0[static_cast<int32>(BodyIndices[t + 2])]);
							const double DistSq = FVector::DistSquared(P, CP);
							if (DistSq <= BestDistSq)
							{
								BestDistSq = DistSq;
								BestTri = t;
								BestCP = CP;
							}
						}
					}
			if (BestTri == INDEX_NONE)
			{
				++Out.HangingVertexCount;
				continue;
			}
			FAnchor A;
			A.GarmVert = v;
			A.I0 = static_cast<int32>(BodyIndices[BestTri]);
			A.I1 = static_cast<int32>(BodyIndices[BestTri + 1]);
			A.I2 = static_cast<int32>(BodyIndices[BestTri + 2]);
			const FVector E1 = Body0[A.I1] - Body0[A.I0];
			const FVector E2 = Body0[A.I2] - Body0[A.I0];
			const FVector R = BestCP - Body0[A.I0];
			const double D11 = FVector::DotProduct(E1, E1);
			const double D12 = FVector::DotProduct(E1, E2);
			const double D22 = FVector::DotProduct(E2, E2);
			const double R1 = FVector::DotProduct(R, E1);
			const double R2 = FVector::DotProduct(R, E2);
			const double Den = D11 * D22 - D12 * D12;
			if (Den <= 1.0e-14) continue;
			A.W1 = (D22 * R1 - D12 * R2) / Den;
			A.W2 = (D11 * R2 - D12 * R1) / Den;
			A.W0 = 1.0 - A.W1 - A.W2;
			Anchors.Add(A);
		}
		if (Anchors.Num() < MinPatchVerts)
		{
			Out.Note = TEXT("Too little cloth lies within LowFreqContactGapMm of the skin.");
			return Out;
		}

		struct FSpans { float NormalMm = 0.0f; float TangentialMm = 0.0f; float DriftMm = 0.0f; float BodyTravelMm = 0.0f; };
		const int32 NumBoxes = Boxes.Num();
		TArray<FVector> Offsets;   // per frame: (tangent, bitangent, normal) offset of the cloth from its skin anchor, cm
		TArray<FVector> AnchorPos; // per frame: world-space skin anchor, cm
		TArray<FVector> Smooth;
		auto Measure = [&](const TArray<TArray<FVector>>& Cloth, const FAnchor& A, FSpans& S) -> bool
		{
			Offsets.SetNum(NumFrames);
			AnchorPos.SetNum(NumFrames);
			for (int32 f = F0; f < FEnd; ++f)
			{
				const FVector& P = Cloth[f][A.GarmVert];
				const FVector& B0 = BodyFramePositions[f][A.I0];
				const FVector& B1 = BodyFramePositions[f][A.I1];
				const FVector& B2 = BodyFramePositions[f][A.I2];
				if (P.ContainsNaN() || B0.ContainsNaN() || B1.ContainsNaN() || B2.ContainsNaN()) return false;
				const FVector T = (B1 - B0).GetSafeNormal();
				const FVector N = FVector::CrossProduct(B1 - B0, B2 - B0).GetSafeNormal();
				if (T.IsNearlyZero() || N.IsNearlyZero()) return false;
				const FVector Bi = FVector::CrossProduct(N, T);
				AnchorPos[f] = B0 * A.W0 + B1 * A.W1 + B2 * A.W2;
				const FVector D = P - AnchorPos[f];
				Offsets[f] = FVector(FVector::DotProduct(D, T), FVector::DotProduct(D, Bi), FVector::DotProduct(D, N));
			}

			auto BoxMean = [&](const TArray<FVector>& Src, const FBoxRange& B) -> FVector
			{
				FVector Sum = FVector::ZeroVector;
				for (int32 k = B.Lo; k <= B.Hi; ++k) Sum += Src[k];
				return Sum / static_cast<double>(B.Hi - B.Lo + 1);
			};

			// Smooth, then split the slow motion into a straight-line drift and the wobble left around it.
			Smooth.SetNum(NumBoxes);
			double MeanT = 0.0;
			FVector MeanP = FVector::ZeroVector;
			for (int32 i = 0; i < NumBoxes; ++i)
			{
				Smooth[i] = BoxMean(Offsets, Boxes[i]);
				MeanT += FrameTimesSec[Boxes[i].Center];
				MeanP += Smooth[i];
			}
			MeanT /= static_cast<double>(NumBoxes);
			MeanP = MeanP / static_cast<double>(NumBoxes);
			double Stt = 0.0;
			FVector Stp = FVector::ZeroVector;
			for (int32 i = 0; i < NumBoxes; ++i)
			{
				const double Dt = FrameTimesSec[Boxes[i].Center] - MeanT;
				Stt += Dt * Dt;
				Stp += (Smooth[i] - MeanP) * Dt;
			}
			const FVector Slope = (Stt > 1.0e-12) ? (Stp / Stt) : FVector::ZeroVector;
			double NMin = DBL_MAX;
			double NMax = -DBL_MAX;
			constexpr int32 NumDirs = 8;
			double DMin[NumDirs];
			double DMax[NumDirs];
			for (int32 d = 0; d < NumDirs; ++d)
			{
				DMin[d] = DBL_MAX;
				DMax[d] = -DBL_MAX;
			}
			FBox BodyBox(ForceInit);
			for (int32 i = 0; i < NumBoxes; ++i)
			{
				const FVector W = Smooth[i] - Slope * (FrameTimesSec[Boxes[i].Center] - MeanT);
				NMin = FMath::Min(NMin, W.Z);
				NMax = FMath::Max(NMax, W.Z);
				for (int32 d = 0; d < NumDirs; ++d)
				{
					const double Ang = UE_DOUBLE_PI * static_cast<double>(d) / static_cast<double>(NumDirs);
					const double Along = W.X * FMath::Cos(Ang) + W.Y * FMath::Sin(Ang);
					DMin[d] = FMath::Min(DMin[d], Along);
					DMax[d] = FMath::Max(DMax[d], Along);
				}
				BodyBox += BoxMean(AnchorPos, Boxes[i]);
			}
			double TangSpan = 0.0;
			for (int32 d = 0; d < NumDirs; ++d) TangSpan = FMath::Max(TangSpan, DMax[d] - DMin[d]);
			S.NormalMm = static_cast<float>((NMax - NMin) * 10.0);
			S.TangentialMm = static_cast<float>(TangSpan * 10.0);
			S.DriftMm = static_cast<float>(Slope.Size() * static_cast<double>(Out.WindowSec) * 10.0);
			S.BodyTravelMm = static_cast<float>((BodyBox.Max - BodyBox.Min).Size() * 10.0);
			return FMath::IsFinite(S.NormalMm) && FMath::IsFinite(S.TangentialMm);
		};

		TArray<int32> KeptAnchors;
		TArray<FVector> KeptPos;
		TArray<float> NormalMm;
		TArray<float> TangentialMm;
		TArray<float> DriftMm;
		TArray<float> TravelMm;
		for (int32 a = 0; a < Anchors.Num(); ++a)
		{
			FSpans S;
			if (!Measure(RenderedFramePositions, Anchors[a], S)) continue;
			KeptAnchors.Add(a);
			KeptPos.Add(Garm0[Anchors[a].GarmVert]);
			NormalMm.Add(S.NormalMm);
			TangentialMm.Add(S.TangentialMm);
			DriftMm.Add(S.DriftMm);
			TravelMm.Add(S.BodyTravelMm);
		}
		Out.SupportedVertexCount = KeptAnchors.Num();
		if (KeptAnchors.Num() < MinPatchVerts)
		{
			Out.Note = TEXT("Too few cloth vertices could be tracked against the skin.");
			return Out;
		}
		auto P95 = [](TArray<float> Values) -> float
		{
			Values.Sort();
			return Values[FMath::Clamp(FMath::FloorToInt32(0.95f * static_cast<float>(Values.Num() - 1)), 0, Values.Num() - 1)];
		};
		Out.P95NormalWobbleMm = P95(NormalMm);
		Out.P95TangentialWobbleMm = P95(TangentialMm);
		Out.P95DriftMm = P95(DriftMm);
		Out.P95BodyTravelMm = P95(TravelMm);

		TArray<int32> NormalPatch;
		TArray<int32> TangentialPatch;
		if (!FindWorstPatchMedian(KeptPos, NormalMm, PatchCellCm, MinPatchVerts, Out.WorstNormalWobbleMm, NormalPatch))
		{
			// Mesh too coarse for 5 cm patches: fall back to the garment-wide P95.
			Out.WorstNormalWobbleMm = Out.P95NormalWobbleMm;
		}
		if (!FindWorstPatchMedian(KeptPos, TangentialMm, PatchCellCm, MinPatchVerts, Out.WorstTangentialWobbleMm, TangentialPatch))
		{
			Out.WorstTangentialWobbleMm = Out.P95TangentialWobbleMm;
		}
		Out.bEvaluated = true;

		// Re-measure the same patches on CPU cloth to tell a solver wobble from one added by the GPU deformer.
		const bool bHasCpu = OptionalPreDeformerCpuPositions && OptionalPreDeformerCpuPositions->Num() == NumFrames &&
			(*OptionalPreDeformerCpuPositions)[F0].Num() == NumG;
		auto CpuPatchMedian = [&](const TArray<int32>& Patch, bool bNormal) -> float
		{
			TArray<float> Vals;
			const int32 N = (Patch.Num() > 0) ? Patch.Num() : KeptAnchors.Num();
			for (int32 i = 0; i < N; ++i)
			{
				FSpans S;
				const int32 K = (Patch.Num() > 0) ? Patch[i] : i;
				if (Measure(*OptionalPreDeformerCpuPositions, Anchors[KeptAnchors[K]], S)) Vals.Add(bNormal ? S.NormalMm : S.TangentialMm);
			}
			if (Vals.Num() == 0) return -1.0f;
			if (Patch.Num() == 0) return P95(Vals);
			Vals.Sort();
			return Vals[Vals.Num() / 2];
		};
		if (bHasCpu)
		{
			bool bCpuSized = true;
			for (int32 f = F0; f < FEnd; ++f) bCpuSized &= ((*OptionalPreDeformerCpuPositions)[f].Num() == NumG);
			if (bCpuSized)
			{
				Out.CpuNormalWobbleMm = CpuPatchMedian(NormalPatch, true);
				Out.CpuTangentialWobbleMm = CpuPatchMedian(TangentialPatch, false);
			}
		}

		const float NormalLimit = Config.MaxAllowedLowFreqNormalWobbleMm;
		const float TangentialLimit = Config.MaxAllowedLowFreqTangentialWobbleMm;
		const bool bNormalOver = NormalLimit > 0.0f && Out.WorstNormalWobbleMm > NormalLimit;
		const bool bTangentialOver = TangentialLimit > 0.0f && Out.WorstTangentialWobbleMm > TangentialLimit;

		// Report the location of whichever measure is worse relative to its own limit.
		const float NormalScore = Out.WorstNormalWobbleMm / FMath::Max(NormalLimit, 0.1f);
		const float TangentialScore = Out.WorstTangentialWobbleMm / FMath::Max(TangentialLimit, 0.1f);
		const bool bNormalWorse = NormalScore >= TangentialScore;
		const TArray<int32>& WorstPatch = bNormalWorse ? NormalPatch : TangentialPatch;
		const TArray<float>& WorstValues = bNormalWorse ? NormalMm : TangentialMm;
		int32 WorstK = (WorstPatch.Num() > 0) ? WorstPatch[0] : 0;
		const int32 NumScan = (WorstPatch.Num() > 0) ? WorstPatch.Num() : KeptAnchors.Num();
		for (int32 i = 0; i < NumScan; ++i)
		{
			const int32 K = (WorstPatch.Num() > 0) ? WorstPatch[i] : i;
			if (WorstValues[K] > WorstValues[WorstK]) WorstK = K;
		}
		Out.WorstVertexIndex = Anchors[KeptAnchors[WorstK]].GarmVert;
		Out.WorstLocationCm = KeptPos[WorstK];

		Out.bGateApplied = (Config.MaxIdleBodyTravelMm <= 0.0f || Out.P95BodyTravelMm <= Config.MaxIdleBodyTravelMm);
		if (!Out.bGateApplied)
		{
			Out.Note = FString::Printf(TEXT("Body is not idle (P95 skin travel %.0fmm); wobble is reported but not gated."), Out.P95BodyTravelMm);
			return Out;
		}
		if (bNormalOver) Out.FailureCodes.Add(TEXT("CLOTH_LOW_FREQ_WOBBLE_NORMAL"));
		if (bTangentialOver) Out.FailureCodes.Add(TEXT("CLOTH_LOW_FREQ_WOBBLE_TANGENTIAL"));
		if (bNormalOver || bTangentialOver)
		{
			const float CpuMm = bNormalWorse ? Out.CpuNormalWobbleMm : Out.CpuTangentialWobbleMm;
			const float RenderedMm = bNormalWorse ? Out.WorstNormalWobbleMm : Out.WorstTangentialWobbleMm;
			if (CpuMm < 0.0f) Out.Source = TEXT("Unknown");
			else if (CpuMm >= RenderedMm * 0.7f) Out.Source = TEXT("CpuClothSolver");
			else if (CpuMm >= RenderedMm * 0.3f) Out.Source = TEXT("BothCpuAndGpu");
			else Out.Source = TEXT("GpuDeformer");
		}
		return Out;
	}

	FClothTemporalJitterReport EvaluateClothTemporalJitterFromFrames(
		const TArray<TArray<FVector>>& RenderedFramePositions,
		const TArray<TArray<FVector>>* OptionalRenderedFrameNormals,
		const TArray<TArray<FVector>>* OptionalPreDeformerCpuPositions,
		const TArray<FTransform>* OptionalFrameReferenceTransforms,
		const TBitArray<>* OptionalBustRoiMask,
		const FClothTemporalJitterConfig& Config,
		const TArray<double>* OptionalFrameTimesSec,
		const TArray<TArray<FVector>>* OptionalBodyBustPositions,
		const TBitArray<>* OptionalBodyBustMask)
	{
		ClothTemporalJitterInternal::FSequenceJitterStats PostStats;
		FClothTemporalJitterReport Report = ClothTemporalJitterInternal::EvaluateClothTemporalJitterInternal(
			RenderedFramePositions,
			OptionalRenderedFrameNormals,
			OptionalPreDeformerCpuPositions,
			OptionalFrameReferenceTransforms,
			OptionalBustRoiMask,
			Config,
			OptionalFrameTimesSec,
			nullptr,
			nullptr,
			nullptr,
			nullptr,
			OptionalBodyBustPositions,
			OptionalBodyBustMask,
			nullptr,
			nullptr,
			nullptr,
			&PostStats);

		if (Report.FailureCode == TEXT("JITTER_INVALID_INPUT"))
		{
			return Report;
		}

		if (!Config.OptionalDiagnosticStripPngPath.IsEmpty() && RenderedFramePositions.Num() > 0)
		{
			FIntrinsicCharacterFrame IdentityFrame;
			if (ClothTemporalJitterInternal::ComposeJitterStripPng(
				Config.OptionalDiagnosticStripPngPath,
				Config.StripResolution,
				Report,
				RenderedFramePositions.Last(),
				PostStats.PerVertRmsMm,
				IdentityFrame,
				FMath::Max(Config.MaxAllowedBustRmsJitterMm * 1.5f, 2.0f)))
			{
				Report.DiagnosticStripPngPath = FPaths::ConvertRelativePathToFull(Config.OptionalDiagnosticStripPngPath);
			}
		}

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — ClothTemporalJitter] %s (%s) Frames=%d Verts=%d(Bust=%d) TD=%.2fx RHI=%s GpuVram=%d | BustRMS=%.2fmm(P95=%.2fmm,Peak=%.2fmm,Flip=%.0f%%) | BodyRMS=%.2fmm CpuRMS=%.2fmm GpuAdded=%.2fmm | NormFlickerP95=%.1fdeg(Peak=%.1fdeg) | Source=%s"),
			Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
			*Report.FailureCode,
			Report.EvaluatedFrameCount,
			Report.AuditedVertexCount,
			Report.BustRoiVertexCount,
			Report.AppliedTimeDilation,
			Report.bUsedHardwareRhi ? TEXT("GPU") : TEXT("CPU"),
			Report.bReadPostDeformerGpuVram ? 1 : 0,
			Report.BustRmsJitterMm,
			Report.BustP95JitterMm,
			Report.BustPeakSnapMm,
			Report.BustSignFlipChatterRate * 100.0f,
			Report.BodyBustRmsJitterMm,
			Report.PreDeformerBustRmsJitterMm,
			Report.GpuDeformerAddedJitterMm,
			Report.BustNormalFlickerP95Deg,
			Report.PeakNormalFlickerDeg,
			*Report.PrimaryJitterSource);

		ClothTemporalJitterInternal::PopulateReportJson(Report);
		return Report;
	}

	FClothTemporalJitterReport RunClothTemporalJitterOptics(
		UObject* BodyMeshOrComponent,
		UObject* GarmentMeshOrComponent,
		UAnimSequenceBase* OptionalAnimationAsset,
		const FClothTemporalJitterConfig& Config)
	{
		FClothTemporalJitterReport Report;
		auto FailWith = [&](const TCHAR* Code, const FString& Msg) -> FClothTemporalJitterReport
		{
			Report.bPassed = false;
			Report.FailureCode = Code;
			Report.FailureCodes.AddUnique(Code);
			Report.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — ClothTemporalJitter] FAIL (%s): %s"), Code, *Msg);
			ClothTemporalJitterInternal::PopulateReportJson(Report);
			return Report;
		};

		USkinnedMeshComponent* BodySkinned = Cast<USkinnedMeshComponent>(BodyMeshOrComponent);
		USkeletalMeshComponent* BodySkel = Cast<USkeletalMeshComponent>(BodyMeshOrComponent);
		if (!BodySkel && BodySkinned && BodySkinned->LeaderPoseComponent.IsValid())
		{
			BodySkel = Cast<USkeletalMeshComponent>(BodySkinned->LeaderPoseComponent.Get());
		}
		USkinnedMeshComponent* GarmentSkinned = Cast<USkinnedMeshComponent>(GarmentMeshOrComponent);
		USkeletalMeshComponent* GarmentSkel = Cast<USkeletalMeshComponent>(GarmentMeshOrComponent);

		if (!IsValid(BodySkinned) || !IsValid(GarmentSkinned) ||
			BodySkinned->IsTemplate() || GarmentSkinned->IsTemplate() ||
			!BodySkinned->IsRegistered() || !GarmentSkinned->IsRegistered())
		{
			return FailWith(TEXT("JITTER_INVALID_INPUT"), TEXT("Body and Garment must be live registered USkinnedMeshComponents."));
		}

		if (OptionalAnimationAsset != nullptr)
		{
			if (!IsValid(OptionalAnimationAsset) || OptionalAnimationAsset->IsA<UAnimMontage>() ||
				OptionalAnimationAsset->IsValidAdditive() || OptionalAnimationAsset->GetPlayLength() <= 0.01f)
			{
				return FailWith(TEXT("JITTER_INVALID_INPUT"), TEXT("OptionalAnimationAsset must be a valid non-additive UAnimSequenceBase with PlayLength > 0.01s."));
			}
		}

		UWorld* LiveWorld = GarmentSkinned->GetWorld() ? GarmentSkinned->GetWorld() : BodySkinned->GetWorld();
		if (!IsValid(LiveWorld))
		{
			return FailWith(TEXT("JITTER_INVALID_INPUT"), TEXT("Components are not attached to a valid UWorld."));
		}

		Report.BodyTargetName = BodySkinned->GetName();
		Report.GarmentTargetName = GarmentSkinned->GetName();
		Report.AnimationName = OptionalAnimationAsset ? OptionalAnimationAsset->GetName() : TEXT("LivePose");

		const bool bHasAnim = (OptionalAnimationAsset != nullptr && IsValid(BodySkel));
		TArray<USkeletalMeshComponent*> IntermediateAnimComps;
		USkeletalMeshComponent* AnimDriver = bHasAnim
			? ResolveExternalAnimationDriverComponent(BodySkel, Config.OptionalAnimationDriverComponent, &IntermediateAnimComps)
			: BodySkel;
		const bool bHasExternalDriver = (bHasAnim && IsValid(AnimDriver) && AnimDriver != BodySkel);
		const bool bGarmentIsSeparateSkel = (IsValid(GarmentSkel) && GarmentSkel != BodySkel);
		const bool bScrubGarmentDirect = bHasAnim && bGarmentIsSeparateSkel && GarmentSkel != AnimDriver && !GarmentSkel->LeaderPoseComponent.IsValid() &&
			!(GarmentSkel->GetAnimationMode() == EAnimationMode::AnimationBlueprint && GarmentSkel->GetAnimInstance() != nullptr);

		// Snapshot animation, ForcedLOD & UChaosClothComponent SimulateInEditor states so everything restores cleanly!
		const IConsoleVariable* GlobalForceLodVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.SkeletalMeshForceLOD"));
		const bool bGlobalForceLodActive = (GlobalForceLodVar != nullptr && GlobalForceLodVar->GetInt() >= 0);
		const int32 PrevBodyForcedLod = BodySkinned->GetForcedLOD();
		const int32 PrevGarmForcedLod = GarmentSkinned->GetForcedLOD();
		const int32 TargetForcedLod = FMath::Max(0, Config.ActiveLOD) + 1;
		if (!bGlobalForceLodActive)
		{
			BodySkinned->SetForcedLOD(TargetForcedLod);
			if (GarmentSkinned != BodySkinned) GarmentSkinned->SetForcedLOD(TargetForcedLod);
		}
		// Sync PredictedLODLevel immediately so SendRenderDynamicData_Concurrent (GPU SkinCache) and
		// ExtractActualWorldGeometryForPrimitive (CPU baseline) evaluate the exact same LOD (SkinnedMeshComponent.cpp:1577-1595).
		if (USkinnedMeshComponent* BodyLeader = Cast<USkinnedMeshComponent>(BodySkinned->LeaderPoseComponent.Get()); IsValid(BodyLeader))
		{
			BodyLeader->UpdateLODStatus();
		}
		BodySkinned->UpdateLODStatus();
		if (GarmentSkinned != BodySkinned)
		{
			if (USkinnedMeshComponent* ThirdLeader = Cast<USkinnedMeshComponent>(GarmentSkinned->LeaderPoseComponent.Get());
				IsValid(ThirdLeader) && ThirdLeader != BodySkinned)
			{
				ThirdLeader->UpdateLODStatus();
			}
			GarmentSkinned->UpdateLODStatus();
		}

		bool bChangedChaosSimInEditor = false;
		if (!LiveWorld->IsGameWorld() && IsChaosClothComponent(GarmentSkinned))
		{
			bool bPrevSimInEditor = false;
			if (ClothTemporalJitterInternal::ReadChaosBoolProp(GarmentSkinned, TEXT("bSimulateInEditor"), bPrevSimInEditor) && !bPrevSimInEditor)
			{
				ClothTemporalJitterInternal::CallChaosBoolSetter(GarmentSkinned, TEXT("SetSimulateInEditor"), true);
				bChangedChaosSimInEditor = true;
			}
		}

		struct FAnimCompSnapshot
		{
			EAnimationMode::Type Mode = EAnimationMode::AnimationBlueprint;
			FSingleAnimationPlayData Data;
			bool bHadSNI = false;
			TWeakObjectPtr<UAnimationAsset> Asset;
			float Time = 0.0f;
			float Rate = 1.0f;
			bool bPlay = false;
			bool bLoop = false;
		};
		auto SaveAnimSnap = [](USkeletalMeshComponent* C) -> FAnimCompSnapshot
		{
			FAnimCompSnapshot S;
			if (!IsValid(C)) return S;
			S.Mode = C->GetAnimationMode();
			S.Data = C->AnimationData;
			if (UAnimSingleNodeInstance* SNI = (S.Mode == EAnimationMode::AnimationSingleNode) ? C->GetSingleNodeInstance() : nullptr)
			{
				S.bHadSNI = true;
				S.Asset = SNI->GetCurrentAsset();
				S.Time = SNI->GetCurrentTime();
				S.bPlay = SNI->IsPlaying();
				S.bLoop = SNI->IsLooping();
				S.Rate = SNI->GetPlayRate();
			}
			return S;
		};
		const FAnimCompSnapshot PrevDriverSnap = bHasAnim ? SaveAnimSnap(AnimDriver) : FAnimCompSnapshot();
		const FAnimCompSnapshot PrevGarmSnap = bScrubGarmentDirect ? SaveAnimSnap(GarmentSkel) : FAnimCompSnapshot();

		// In a running Play world, step the whole game and leave its own settings for the garment alone.
		FScopedPlayStepper PlayStepper;
		const bool bPlay = Config.bStepRealPlay && PlayStepper.Begin(LiveWorld, BodySkinned, GarmentSkinned);
		if (bPlay && bHasAnim) PlayStepper.SetExpectedMotion(AnimDriver, OptionalAnimationAsset);

		FSkeletalAuditGuardOptions DriverGuardOpts;
		DriverGuardOpts.bEnableEditorAnimation = !bPlay;
		DriverGuardOpts.bEnableEditorCloth = false;
		DriverGuardOpts.bForceEnableAnimation = true;
		FScopedSkeletalAuditGuard ExternalDriverGuard;
		if (bHasExternalDriver && AnimDriver != GarmentSkel) ExternalDriverGuard.Attach(AnimDriver, DriverGuardOpts);

		TArray<TWeakObjectPtr<USkeletalMeshComponent>> WeakIntermediateComps;
		TArray<FScopedSkeletalAuditGuard> IntermediateGuards;
		for (USkeletalMeshComponent* IC : IntermediateAnimComps)
		{
			if (IsValid(IC) && IC != AnimDriver && IC != BodySkel && IC != GarmentSkel)
			{
				WeakIntermediateComps.Add(IC);
				IntermediateGuards.Emplace(IC, DriverGuardOpts);
			}
		}

		FSkeletalAuditGuardOptions BodyGuardOpts;
		BodyGuardOpts.bEnableEditorAnimation = !bPlay;
		BodyGuardOpts.bEnableEditorCloth = !bPlay && (BodySkel == GarmentSkel);
		BodyGuardOpts.bForceEnableAnimation = bHasAnim || (IsValid(BodySkel) && (BodySkel->GetPostProcessInstance() != nullptr || BodySkel->GetAnimInstance() != nullptr));
		BodyGuardOpts.bCreateTempClothActorsIfNeeded = (BodySkel == GarmentSkel);
		BodyGuardOpts.bRecreateClothOnRestore = Config.bRestoreStateOnExit && (BodySkel == GarmentSkel);
		FScopedSkeletalAuditGuard BodyGuard;
		if (IsValid(BodySkel)) BodyGuard.Attach(BodySkel, BodyGuardOpts);

		FSkeletalAuditGuardOptions GarmGuardOpts;
		GarmGuardOpts.bEnableEditorAnimation = !bPlay;
		GarmGuardOpts.bEnableEditorCloth = !bPlay;
		GarmGuardOpts.bForceEnableAnimation = bScrubGarmentDirect || (bHasExternalDriver && GarmentSkel == AnimDriver) || (IsValid(GarmentSkel) && (GarmentSkel->GetAnimInstance() != nullptr || GarmentSkel->GetPostProcessInstance() != nullptr));
		GarmGuardOpts.bCreateTempClothActorsIfNeeded = true;
		GarmGuardOpts.bRecreateClothOnRestore = Config.bRestoreStateOnExit;
		FScopedSkeletalAuditGuard GarmGuard;
		if (bGarmentIsSeparateSkel && (!bPlay || bScrubGarmentDirect)) GarmGuard.Attach(GarmentSkel, GarmGuardOpts);

		// Keep separate CopyPoseFromMesh companion Face (standard split MetaHuman Face_AnimBP) synchronized
		// with Body across every frame AND on exit restore so a frozen Face collar never collides into walking cloth!
		FScopedCompanionFaceSync CompanionFaceSync;
		if (!bPlay) CompanionFaceSync.Attach(BodySkinned, AnimDriver, &IntermediateAnimComps, GarmentSkinned);

		FScopedIntCVarOverrides ScopedClothSync(/*bInFlushBeforeAndAfter=*/false);
		if (!Config.bPreserveTimeStepSmoothing && !bPlay)
		{
			ScopedClothSync.OverrideInt(TEXT("p.ChaosCloth.UseTimeStepSmoothing"), 0);
		}
		if (!bPlay) ScopedClothSync.OverrideInt(TEXT("p.ClothPhysics.WaitForParallelClothTask"), 0);

		TWeakObjectPtr<USkeletalMeshComponent> WeakAnimDriver(AnimDriver);
		TWeakObjectPtr<USkeletalMeshComponent> WeakBodySkel(BodySkel);
		TWeakObjectPtr<USkinnedMeshComponent> WeakBodySkinned(BodySkinned);
		TWeakObjectPtr<USkeletalMeshComponent> WeakGarmSkel(GarmentSkel);
		TWeakObjectPtr<USkinnedMeshComponent> WeakGarmSkinned(GarmentSkinned);
		TWeakObjectPtr<UWorld> WeakWorld(LiveWorld);

		ON_SCOPE_EXIT
		{
			if (USkeletalMeshComponent* G = WeakGarmSkel.Get(); IsValid(G))
			{
				G->WaitForExistingParallelClothSimulation_GameThread();
			}
			if (USkeletalMeshComponent* B = WeakBodySkel.Get(); IsValid(B))
			{
				B->WaitForExistingParallelClothSimulation_GameThread();
			}
			auto RestoreAnimSnap = [](USkeletalMeshComponent* C, const FAnimCompSnapshot& S)
			{
				if (!IsValid(C)) return;
				if (S.Mode == EAnimationMode::AnimationSingleNode)
				{
					C->SetAnimationMode(EAnimationMode::AnimationSingleNode);
					C->AnimationData = S.Data;
					C->SetAnimation(S.bHadSNI ? S.Asset.Get() : S.Data.AnimToPlay.Get());
					C->SetPlayRate(S.Rate);
					C->SetPosition(S.Time, false);
					if (S.bPlay) C->Play(S.bLoop);
					else C->Stop();
				}
				else
				{
					C->AnimationData = S.Data;
					C->SetAnimationMode(S.Mode);
				}
				C->TickAnimation(0.0f, false);
				C->RefreshBoneTransforms(nullptr);
				FinalizeBoneTransformsAndRefreshFollowers(C, /*bMarkRenderDirty=*/true);
			};
			if (Config.bRestoreStateOnExit)
			{
				if (bHasAnim)
				{
					RestoreAnimSnap(WeakAnimDriver.Get(), PrevDriverSnap);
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
						if (USkeletalMeshComponent* B = WeakBodySkel.Get(); IsValid(B))
						{
							B->TickAnimation(0.0f, false);
							if (USkeletalMeshComponent* B2 = WeakBodySkel.Get(); IsValid(B2))
							{
								B2->RefreshBoneTransforms(nullptr);
								if (USkeletalMeshComponent* B3 = WeakBodySkel.Get(); IsValid(B3))
								{
									FinalizeBoneTransformsAndRefreshFollowers(B3, /*bMarkRenderDirty=*/true);
								}
							}
						}
					}
				}
				if (bScrubGarmentDirect)
				{
					RestoreAnimSnap(WeakGarmSkel.Get(), PrevGarmSnap);
				}
				else if (USkeletalMeshComponent* GAnimBp = WeakGarmSkel.Get();
					IsValid(GAnimBp) && GAnimBp != WeakBodySkel.Get() && GAnimBp != WeakAnimDriver.Get() &&
					!GAnimBp->LeaderPoseComponent.IsValid() &&
					(GAnimBp->GetAnimInstance() != nullptr || GAnimBp->GetPostProcessInstance() != nullptr))
				{
					// Re-evaluate CopyPoseFromMesh / IKRetarget garment back onto the restored Body pose
					// BEFORE teleport-resetting live cloth so cloth never snaps onto a stale mid-walk garment pose!
					GAnimBp->TickAnimation(0.0f, false);
					if (USkeletalMeshComponent* GAnimBp2 = WeakGarmSkel.Get(); IsValid(GAnimBp2))
					{
						GAnimBp2->RefreshBoneTransforms(nullptr);
						if (USkeletalMeshComponent* GAnimBp3 = WeakGarmSkel.Get(); IsValid(GAnimBp3))
						{
							FinalizeBoneTransformsAndRefreshFollowers(GAnimBp3, /*bMarkRenderDirty=*/true);
						}
					}
				}
				// Re-sync separate CopyPoseFromMesh companion Face back onto the restored Body pose!
				CompanionFaceSync.SyncPoseFromBody(/*bMarkRenderDirty=*/true);
				// Teleport-reset live cloth particles onto the restored pose so subsequent lenses
				// (e.g. DrapeAndLayering) never inherit stale mid-walk cloth velocity or displacement!
				if (bPlay)
				{
					PlayStepper.ResetCloth();
				}
				else if (USkinnedMeshComponent* GReset = WeakGarmSkinned.Get(); IsValid(GReset))
				{
					ResetClothSimulationAfterPoseRestore(GReset);
				}
				if (USkinnedMeshComponent* BReset = WeakBodySkinned.Get(); !bPlay && IsValid(BReset) && BReset != WeakGarmSkinned.Get())
				{
					ResetClothSimulationAfterPoseRestore(BReset);
				}
			}
			if (bChangedChaosSimInEditor)
			{
				if (USkinnedMeshComponent* GChaos = WeakGarmSkinned.Get(); IsValid(GChaos))
				{
					ClothTemporalJitterInternal::CallChaosBoolSetter(GChaos, TEXT("SetSimulateInEditor"), false);
				}
			}
			USkinnedMeshComponent* BSk = WeakBodySkinned.Get();
			USkinnedMeshComponent* GSk = WeakGarmSkinned.Get();
			if (!bGlobalForceLodActive)
			{
				if (IsValid(BSk)) BSk->SetForcedLOD(PrevBodyForcedLod);
				if (IsValid(GSk) && GSk != BSk) GSk->SetForcedLOD(PrevGarmForcedLod);
			}
			if (IsValid(BSk))
			{
				if (USkinnedMeshComponent* BodyLeader = Cast<USkinnedMeshComponent>(BSk->LeaderPoseComponent.Get()); IsValid(BodyLeader))
				{
					BodyLeader->UpdateLODStatus();
				}
				BSk->UpdateLODStatus();
			}
			if (IsValid(GSk) && GSk != BSk)
			{
				if (USkinnedMeshComponent* ThirdLeader = Cast<USkinnedMeshComponent>(GSk->LeaderPoseComponent.Get());
					IsValid(ThirdLeader) && ThirdLeader != BSk)
				{
					ThirdLeader->UpdateLODStatus();
				}
				GSk->UpdateLODStatus();
			}
			if (UWorld* W = WeakWorld.Get(); IsValid(W))
			{
				W->SendAllEndOfFrameUpdates();
			}
		};

		auto InitScrubSingleNode = [&](USkeletalMeshComponent* C)
		{
			if (!IsValid(C)) return;
			C->SetAnimationMode(EAnimationMode::AnimationSingleNode);
			if (C->GetSingleNodeInstance() == nullptr) C->InitAnim(true);
			C->SetAnimation(OptionalAnimationAsset);
			C->Stop();
		};
		if (bHasAnim) InitScrubSingleNode(AnimDriver);
		if (bScrubGarmentDirect) InitScrubSingleNode(GarmentSkel);

		const float SafeFps = FMath::Clamp(Config.TargetFps, 15.0f, 240.0f);
		const float SafeTimeDilation = FMath::Clamp(Config.TimeDilation, 0.02f, 2.0f);
		const float SafeRateScale = bHasAnim ? GetSafeAnimRateScale(OptionalAnimationAsset) : 1.0f;
		const float BaseDt = 1.0f / SafeFps;
		const int32 NumJitterFrames = FMath::Clamp(Config.MeasuredFrameCount, 6, 120);
		// Slow wobble needs seconds of motion, so it gets its own frames after the jitter frames. The jitter metrics still
		// see exactly NumJitterFrames, which keeps their calibration unchanged. A combined body+garment mesh has no
		// separate skin to measure against.
		const bool bCaptureWobble = Config.bEnableLowFreqWobble && BodySkinned != GarmentSkinned;
		const int32 NumWobbleFrames = bCaptureWobble
			? FMath::Clamp(FMath::CeilToInt32((FMath::Clamp(Config.LowFreqWindowSec, 1.0f, 8.0f) + 0.15f) * SafeFps / SafeTimeDilation), 8, 120)
			: 0;
		const int32 NumFrames = NumJitterFrames + NumWobbleFrames;
		const float WarmupSec = FMath::Clamp(Config.WarmupSettleSec, 0.0f, 2.0f);
		const float ClipLen = bHasAnim ? FMath::Max(OptionalAnimationAsset->GetPlayLength(), 0.02f) : 1.0f;

		const bool bHardwareRhi = (!GUsingNullRHI && GDynamicRHI != nullptr && FApp::CanEverRender());
		Report.bUsedHardwareRhi = bHardwareRhi;
		FCaptureSession Session(LiveWorld, 256, /*bInEnableHardwareRhi=*/bHardwareRhi);
		USkinnedMeshComponent* CompanionFace = FindCompanionFaceSkinnedComponent(BodySkinned);
		TWeakObjectPtr<USkinnedMeshComponent> WeakFace(CompanionFace);

		// Resolve multi-zone reference bones (UpperTorso spine_04 for bust/bodice, Pelvis for hips, Root/ComponentTransform
		// for lower skirt/ankle hems) so rotating spine_04 never projects a 125 cm lever-arm arc onto calm ankle hems!
		int32 TorsoRefBoneIdx = INDEX_NONE;
		int32 PelvisRefBoneIdx = INDEX_NONE;
		if (IsValid(BodySkel) && BodySkel->GetSkeletalMeshAsset())
		{
			const FReferenceSkeleton& RefS = BodySkel->GetSkeletalMeshAsset()->GetRefSkeleton();
			const TCHAR* CandTorso[] = { TEXT("spine_04"), TEXT("spine_03"), TEXT("Spine2"), TEXT("spine_02"), TEXT("pelvis"), TEXT("Hips") };
			for (const TCHAR* BN : CandTorso)
			{
				TorsoRefBoneIdx = RefS.FindBoneIndex(FName(BN));
				if (TorsoRefBoneIdx != INDEX_NONE) break;
			}
			const TCHAR* CandPelvis[] = { TEXT("pelvis"), TEXT("Hips"), TEXT("hip"), TEXT("mixamorig:Hips") };
			for (const TCHAR* BN : CandPelvis)
			{
				PelvisRefBoneIdx = RefS.FindBoneIndex(FName(BN));
				if (PelvisRefBoneIdx != INDEX_NONE) break;
			}
		}

		auto StepFrame = [&](float AnimT, float StepDt)
		{
			if (bPlay)
			{
				if (USkeletalMeshComponent* D = WeakAnimDriver.Get(); bHasAnim && IsValid(D)) D->SetPosition(AnimT, false);
				if (USkeletalMeshComponent* G = WeakGarmSkel.Get(); bScrubGarmentDirect && IsValid(G)) G->SetPosition(AnimT, false);
				if (!PlayStepper.StepFrame(StepDt)) return;
				if (PlayStepper.IsGarmentSimulating()) Report.bSteppedLiveClothSimulation = true;
				return;
			}
			if (bHasExternalDriver)
			{
				if (USkeletalMeshComponent* D = WeakAnimDriver.Get(); IsValid(D) && D->IsRegistered())
				{
					D->SetPosition(AnimT, false);
					D->TickAnimation(StepDt, false);
					if (!WeakAnimDriver.IsValid()) return;
					D->RefreshBoneTransforms(nullptr);
					if (!WeakAnimDriver.IsValid()) return;
					D->UpdateComponentToWorld();
					FinalizeBoneTransformsAndRefreshFollowers(D, /*bMarkRenderDirty=*/true);
					if (!WeakAnimDriver.IsValid()) return;
				}
				for (const TWeakObjectPtr<USkeletalMeshComponent>& WeakIC : WeakIntermediateComps)
				{
					if (USkeletalMeshComponent* IC = WeakIC.Get(); IsValid(IC) && IC->IsRegistered())
					{
						IC->TickAnimation(StepDt, false);
						if (!WeakIC.IsValid()) return;
						IC->RefreshBoneTransforms(nullptr);
						if (!WeakIC.IsValid()) return;
						IC->UpdateComponentToWorld();
						FinalizeBoneTransformsAndRefreshFollowers(IC, /*bMarkRenderDirty=*/true);
						if (!WeakIC.IsValid()) return;
					}
				}
			}
			USkeletalMeshComponent* B = WeakBodySkel.Get();
			if (IsValid(B) && B->IsRegistered())
			{
				if (bHasAnim && !bHasExternalDriver)
				{
					B->SetPosition(AnimT, false);
				}
				if (bHasAnim || B->GetPostProcessInstance() != nullptr || B->GetAnimInstance() != nullptr)
				{
					B->TickAnimation(StepDt, false);
					if (!WeakBodySkel.IsValid()) return;
					B->RefreshBoneTransforms(nullptr);
					if (!WeakBodySkel.IsValid()) return;
					B->UpdateComponentToWorld();
					FinalizeBoneTransformsAndRefreshFollowers(B, /*bMarkRenderDirty=*/true);
					if (!WeakBodySkel.IsValid()) return;
					CompanionFaceSync.SyncPoseFromBody(/*bMarkRenderDirty=*/true);
					B = WeakBodySkel.Get();
					if (!IsValid(B)) return;
				}
				TickActorNonSkeletalHelperComponents(B->GetOwner(), StepDt);
				B = WeakBodySkel.Get();
				if (IsValid(B) && B->IsRegistered())
				{
					if (!B->bDisableClothSimulation && B->GetClothingSimulationInteractor() != nullptr)
					{
						B->TickClothing(StepDt, B->ClothTickFunction);
						if (WeakBodySkel.IsValid())
						{
							B->WaitForExistingParallelClothSimulation_GameThread();
						}
						if (WeakBodySkel.Get() == WeakGarmSkel.Get()) Report.bSteppedLiveClothSimulation = true;
					}
					if (USkeletalMeshComponent* BDirty = WeakBodySkel.Get(); IsValid(BDirty))
					{
						BDirty->MarkRenderDynamicDataDirty();
					}
				}
			}
			if (USkeletalMeshComponent* G = WeakGarmSkel.Get(); IsValid(G) && G->IsRegistered() && G != WeakBodySkel.Get())
			{
				if (G != WeakAnimDriver.Get())
				{
					if (bScrubGarmentDirect)
					{
						G->SetPosition(AnimT, false);
					}
					if (bScrubGarmentDirect || G->GetAnimInstance() != nullptr || G->GetPostProcessInstance() != nullptr)
					{
						G->TickAnimation(StepDt, false);
						if (!WeakGarmSkel.IsValid()) return;
						G->RefreshBoneTransforms(nullptr);
						if (!WeakGarmSkel.IsValid()) return;
					}
					G->UpdateComponentToWorld();
					G->FinalizeBoneTransform();
				}
				G = WeakGarmSkel.Get();
				if (IsValid(G) && G->IsRegistered())
				{
					if (!G->bDisableClothSimulation && G->GetClothingSimulationInteractor() != nullptr)
					{
						G->TickClothing(StepDt, G->ClothTickFunction);
						if (WeakGarmSkel.IsValid())
						{
							G->WaitForExistingParallelClothSimulation_GameThread();
						}
						Report.bSteppedLiveClothSimulation = true;
					}
					if (USkeletalMeshComponent* GDirty = WeakGarmSkel.Get(); IsValid(GDirty))
					{
						GDirty->MarkRenderDynamicDataDirty();
					}
				}
			}
			else if (USkinnedMeshComponent* GChaos = WeakGarmSkinned.Get(); IsValid(GChaos) && IsChaosClothComponent(GChaos))
			{
				FScopedIntCVarOverrides LocalWait(/*bInFlushBeforeAndAfter=*/false);
				LocalWait.OverrideInt(TEXT("p.ClothPhysics.WaitForParallelClothTask"), 1);
				static_cast<UActorComponent*>(GChaos)->TickComponent(StepDt, LEVELTICK_All, &GChaos->PrimaryComponentTick);
				if (USkinnedMeshComponent* GChaosAfter = WeakGarmSkinned.Get(); IsValid(GChaosAfter))
				{
					GChaosAfter->MarkRenderDynamicDataDirty();
					Report.bSteppedLiveClothSimulation = true;
				}
			}
		};

		// Warmup settle: run full 1x gravity settle, then append a brief slow-mo tail when SafeTimeDilation < 0.99
		// so p.ChaosCloth.UseTimeStepSmoothing=1 converges SmoothedDeltaTime without cannibalizing 1x gravity settle!
		if (bPlay && bHasAnim) PlayStepper.ResetCloth();
		const int32 WarmSteps = FMath::RoundToInt32(WarmupSec * SafeFps);
		const int32 SlowMoTailSteps = (SafeTimeDilation < 0.99f && WarmSteps > 0)
			? FMath::Clamp(WarmSteps / 2, 6, 12)
			: 0;
		for (int32 w = 0; w < WarmSteps; ++w)
		{
			StepFrame(0.0f, BaseDt);
		}
		for (int32 w = 0; w < SlowMoTailSteps; ++w)
		{
			StepFrame(0.0f, BaseDt * SafeTimeDilation);
		}

		// Record N consecutive rendered frames (dispatching Body+Face strictly BEFORE Garment each frame!)
		TArray<TArray<FVector>> RenderedFrames;
		TArray<TArray<FVector>> RenderedNormals;
		TArray<TArray<FVector>> CpuFrames;
		TArray<TArray<FVector>> BodyFrames;
		TArray<ClothTemporalJitterInternal::FMultiZoneFrameRef> MultiZoneRefs;
		TArray<ClothTemporalJitterInternal::FVertRefZoneBlend> VertRefBlends;
		TArray<double> FrameTimesSec;
		TBitArray<> SkipDiscontinuityFrames;
		TBitArray<> ValidSectionMask;
		TBitArray<> BodyBustRoiMask;
		TBitArray<> BodyValidSectionMask;
		RenderedFrames.Reserve(NumFrames);
		RenderedNormals.Reserve(NumFrames);
		CpuFrames.Reserve(NumFrames);
		BodyFrames.Reserve(NumFrames);
		MultiZoneRefs.Reserve(NumFrames);
		FrameTimesSec.Reserve(NumFrames);

		FIntrinsicCharacterFrame CharFrame = DeriveIntrinsicCharacterFrame(BodySkinned, true);
		FAnatomicalBustRegion BustRegion;
		TBitArray<> BustRoiMask;
		bool bBuiltBustMask = false;
		bool bBuiltBodyBustMask = false;
		bool bTrackBody = false;
		TArray<uint32> BodyTriIndices;
		int32 NumCpuInJitterWindow = 0;
		int32 NumBodyInJitterWindow = 0;
		int32 ExpectedActiveLod = INDEX_NONE;
		bool bExpectedRenderOrder = false;
		bool bExpectedGpuVram = false;
		int32 ExpectedBodyActiveLod = INDEX_NONE;
		bool bExpectedBodyRenderOrder = false;
		bool bExpectedBodyGpuVram = false;
		bool bPendingLoopWrap = false;
		float CurAnimT = 0.0f;
		double ElapsedCaptureSec = 0.0;

		for (int32 f = 0; f < NumFrames; ++f)
		{
			if (!WeakBodySkinned.IsValid() || !WeakGarmSkinned.IsValid()) break;

			float ThisDt = BaseDt;
			if (Config.bEnablePieHitchSpikes && f > 0 && (f % 10 == 0))
			{
				ThisDt = FMath::Clamp(BaseDt * 1.75f, BaseDt, 0.050f);
			}
			// Clamp fast-forward + hitch dt AFTER applying SafeTimeDilation so 2.0x + hitch never injects a 0.100s physics bomb!
			const float EffectiveStepDt = (SafeTimeDilation > 1.0f)
				? FMath::Min(ThisDt * SafeTimeDilation, FMath::Max(0.050f, BaseDt * SafeTimeDilation))
				: (ThisDt * SafeTimeDilation);
			const float AnimAdvance = EffectiveStepDt * SafeRateScale;
			ElapsedCaptureSec += static_cast<double>(EffectiveStepDt);
			const bool bWrappedLoop = bHasAnim && (CurAnimT + AnimAdvance >= ClipLen);
			CurAnimT = bHasAnim ? FMath::Fmod(CurAnimT + AnimAdvance, ClipLen) : 0.0f;
			StepFrame(CurAnimT, EffectiveStepDt);

			if (!WeakBodySkinned.IsValid() || !WeakGarmSkinned.IsValid() || (bPlay && !PlayStepper.IsActive())) break;

			// Advance engine/scene frame counter in unpaused live game/PIE worlds (in Editor worlds,
			// PrepareFrameForComponents already increments GFrameCounter & Scene frame once per frame!).
			if (UWorld* W = WeakWorld.Get(); IsValid(W))
			{
				if (W->IsGameWorld() && !W->IsPaused())
				{
					++GFrameCounter;
					if (W->Scene) W->Scene->IncrementFrameNumber();
				}
				W->SendAllEndOfFrameUpdates();
			}

			// 0. Prepare SkinCache / follower / morph state ONCE BEFORE both CPU and GPU captures so
			// EnsureComponentSkinCacheReady cannot mutate garment transforms between CpuG and GarmGpu!
			{
				TArray<UPrimitiveComponent*> PrepComps;
				PrepComps.Add(WeakBodySkinned.Get());
				if (WeakFace.IsValid() && WeakFace.Get() != WeakBodySkinned.Get() && WeakFace.Get() != WeakGarmSkinned.Get())
				{
					PrepComps.Add(WeakFace.Get());
				}
				if (WeakGarmSkinned.Get() != WeakBodySkinned.Get())
				{
					PrepComps.Add(WeakGarmSkinned.Get());
				}
				Session.PrepareFrameForComponents(PrepComps);
			}
			if (!WeakBodySkinned.IsValid() || !WeakGarmSkinned.IsValid()) break;

			// 1. Pre-deformer CPU geometry at the exact prepared state (includes live Chaos Cloth without GPU MeshDeformer / SceneViewExtension)
			FActualGpuMeshReadbackData CpuG;
			const bool bGotCpu = WeakGarmSkinned.IsValid() &&
				ExtractActualWorldGeometryForPrimitive(WeakGarmSkinned.Get(), CpuG) && CpuG.WorldPositions.Num() > 0;

			// 2. Post-deformer live GPU FGPUSkinCache VRAM (Body + Face strictly BEFORE Garment!)
			const FActualGpuMeshReadbackData* BodyGpu = nullptr;
			const FActualGpuMeshReadbackData* GarmGpu = nullptr;
			const FActualGpuMeshReadbackData* FaceGpu = nullptr;
			const bool bGotGpuRead = DispatchAndReadBodyBeforeGarmentGpuGeometry(
				Session,
				WeakBodySkinned.Get(),
				WeakGarmSkinned.Get(),
				WeakFace.Get(),
				BodyGpu,
				GarmGpu,
				&FaceGpu,
				/*bPrepareSession=*/false) && GarmGpu != nullptr && GarmGpu->WorldPositions.Num() > 0;
			// On Hardware RHI, require genuine post-deformer GPU VRAM for bGotGpu so a silent software fallback
			// cannot masquerade as post-deformer GPU output or mix vertex layouts mid-sequence.
			const bool bGotGpu = bGotGpuRead && (!bHardwareRhi || GarmGpu->bReadFromGpuVram);

			if (!WeakBodySkinned.IsValid() || !WeakGarmSkinned.IsValid()) break;

			// If cold frame 0 (or 0..1) on Hardware RHI fell back to CPU before GPU SkinCache warmed up,
			// reset the < 3-frame CPU prefix as soon as genuine GPU VRAM arrives (provided >= 3 frames remain)!
			if (bHardwareRhi && bBuiltBustMask && !bExpectedGpuVram && bGotGpu && GarmGpu->bReadFromGpuVram &&
				RenderedFrames.Num() < 3 && (NumFrames - f) >= 3)
			{
				RenderedFrames.Reset();
				RenderedNormals.Reset();
				CpuFrames.Reset();
				BodyFrames.Reset();
				MultiZoneRefs.Reset();
				VertRefBlends.Reset();
				FrameTimesSec.Reset();
				SkipDiscontinuityFrames.Reset();
				ValidSectionMask.Empty();
				BustRoiMask.Empty();
				BodyBustRoiMask.Empty();
				BodyValidSectionMask.Empty();
				bBuiltBustMask = false;
				bBuiltBodyBustMask = false;
				bTrackBody = false;
				BodyTriIndices.Reset();
				ExpectedActiveLod = INDEX_NONE;
				bExpectedRenderOrder = false;
				bExpectedGpuVram = false;
				ExpectedBodyActiveLod = INDEX_NONE;
				bExpectedBodyRenderOrder = false;
				bExpectedBodyGpuVram = false;
				bPendingLoopWrap = false;
			}

			// Once >= 3 CPU-fallback frames are latched on Hardware RHI, stay on CpuG instead of choosing
			// GarmGpu only to reject it at the source-kind consistency gate.
			const bool bUseGpuForFrame = bGotGpu && (!bHardwareRhi || !bBuiltBustMask || bExpectedGpuVram);
			if (!bUseGpuForFrame && !bGotCpu)
			{
				bPendingLoopWrap |= bWrappedLoop;
				continue;
			}
			const FActualGpuMeshReadbackData& ActiveG = bUseGpuForFrame ? *GarmGpu : CpuG;

			// Build anterior bust/chest ROI mask & ValidSectionVertexMask on first captured frame
			if (!bBuiltBustMask)
			{
				ExpectedActiveLod = ActiveG.ActiveLOD;
				bExpectedRenderOrder = ActiveG.bVerticesInRenderOrder;
				bExpectedGpuVram = ActiveG.bReadFromGpuVram;
				if (ActiveG.ValidSectionVertexMask.Num() == ActiveG.WorldPositions.Num())
				{
					ValidSectionMask.Init(false, ActiveG.ValidSectionVertexMask.Num());
					for (int32 vm = 0; vm < ActiveG.ValidSectionVertexMask.Num(); ++vm)
					{
						ValidSectionMask[vm] = ActiveG.ValidSectionVertexMask[vm];
					}
				}
				CharFrame = DeriveIntrinsicCharacterFrame(WeakBodySkinned.Get(), true);
				if (BodyGpu && ResolveAnatomicalBustRegion(WeakBodySkinned.Get(), *BodyGpu, FaceGpu, CharFrame, BustRegion) && BustRegion.bValid)
				{
					const double BustLoUp = BustRegion.UnderbustUp - 2.0;
					const double BustHiUp = BustRegion.CollarUp - 1.0;
					const double MaxLatCm = FMath::Min(BustRegion.TorsoHalfWidthCm * 0.92, 17.5);
					BustRoiMask.Init(false, ActiveG.WorldPositions.Num());
					int32 BustHits = 0;
					for (int32 v = 0; v < ActiveG.WorldPositions.Num(); ++v)
					{
						if (ActiveG.ValidSectionVertexMask.IsValidIndex(v) && !ActiveG.ValidSectionVertexMask[v]) continue;
						const FVector Rel = ActiveG.WorldPositions[v] - CharFrame.Origin;
						const double U = FVector::DotProduct(Rel, CharFrame.UpAxis);
						const double F = FVector::DotProduct(Rel, CharFrame.FwdAxis);
						const double LA = FMath::Abs(FVector::DotProduct(Rel, CharFrame.LeftAxis));
						if (U >= BustLoUp && U <= BustHiUp && F > 0.5 && LA <= MaxLatCm)
						{
							BustRoiMask[v] = true;
							++BustHits;
						}
					}
					if (BustHits < 4)
					{
						BustRoiMask.Init(true, ActiveG.WorldPositions.Num());
					}
				}
				else
				{
					const FBox BodyBox = WeakBodySkinned->Bounds.GetBox();
					const double SpanUp = FMath::Max(BodyBox.GetSize().Z, 20.0);
					const double MinUp = FVector::DotProduct(BodyBox.Min - CharFrame.Origin, CharFrame.UpAxis);
					const double BustLoUp = MinUp + SpanUp * 0.56;
					const double BustHiUp = MinUp + SpanUp * 0.80;
					BustRoiMask.Init(false, ActiveG.WorldPositions.Num());
					int32 BustHits = 0;
					for (int32 v = 0; v < ActiveG.WorldPositions.Num(); ++v)
					{
						if (ActiveG.ValidSectionVertexMask.IsValidIndex(v) && !ActiveG.ValidSectionVertexMask[v]) continue;
						const FVector Rel = ActiveG.WorldPositions[v] - CharFrame.Origin;
						const double U = FVector::DotProduct(Rel, CharFrame.UpAxis);
						const double F = FVector::DotProduct(Rel, CharFrame.FwdAxis);
						const double LA = FMath::Abs(FVector::DotProduct(Rel, CharFrame.LeftAxis));
						if (U >= BustLoUp && U <= BustHiUp && F > 0.5 && LA <= 18.0)
						{
							BustRoiMask[v] = true;
							++BustHits;
						}
					}
					if (BustHits < 4)
					{
						BustRoiMask.Init(true, ActiveG.WorldPositions.Num());
					}
				}
				// Assign smooth C^1 per-vertex multi-zone reference blends once on frame 0:
				//   Bust/bodice -> 100% UpperTorso (spine_04/spine_03)
				//   Upper waist -> pelvis smoothly blends UpperTorso -> Pelvis across [PelvisCutUp+4 .. PelvisCutUp-8]
				//   Mid/lower skirt -> smoothly blends Pelvis -> Root across [PelvisCutUp-14 .. PelvisCutUp-30]
				// Eliminates both spine_04 lever-arm arcs on ankle hems AND sharp horizontal Pelvis/Root cutoff seams!
				VertRefBlends.Init(ClothTemporalJitterInternal::FVertRefZoneBlend{}, ActiveG.WorldPositions.Num());
				const double PelvisCutUp = BustRegion.bValid
					? BustRegion.PelvisUp
					: (FVector::DotProduct(WeakBodySkinned->Bounds.GetBox().Min - CharFrame.Origin, CharFrame.UpAxis) +
					   FMath::Max(WeakBodySkinned->Bounds.GetBox().GetSize().Z, 20.0) * 0.48);
				for (int32 v = 0; v < ActiveG.WorldPositions.Num(); ++v)
				{
					if (BustRoiMask.IsValidIndex(v) && BustRoiMask[v])
					{
						VertRefBlends[v] = { 0.0f, 0.0f };
						continue;
					}
					const double U = FVector::DotProduct(ActiveG.WorldPositions[v] - CharFrame.Origin, CharFrame.UpAxis);
					// Note: UE 5.9 FMath::SmoothStep(A, B, X) requires A < B (returns 0 if X < A, 1 if X >= B).
					const float PelvAlpha = static_cast<float>(1.0 - FMath::SmoothStep(PelvisCutUp - 8.0, PelvisCutUp + 4.0, U));
					const float RootAlpha = static_cast<float>(1.0 - FMath::SmoothStep(PelvisCutUp - 30.0, PelvisCutUp - 14.0, U));
					VertRefBlends[v] = { PelvAlpha, RootAlpha };
				}
				// Build matching anterior bust ROI mask on BodyGpu to separate SBP bare-breast oscillation ("BodyDriven")!
				if (BodyGpu && BodyGpu->WorldPositions.Num() > 0)
				{
					const double BustLoUp = BustRegion.bValid
						? (BustRegion.UnderbustUp - 2.0)
						: (FVector::DotProduct(WeakBodySkinned->Bounds.GetBox().Min - CharFrame.Origin, CharFrame.UpAxis) +
						   FMath::Max(WeakBodySkinned->Bounds.GetBox().GetSize().Z, 20.0) * 0.56);
					const double BustHiUp = BustRegion.bValid
						? (BustRegion.CollarUp - 1.0)
						: (FVector::DotProduct(WeakBodySkinned->Bounds.GetBox().Min - CharFrame.Origin, CharFrame.UpAxis) +
						   FMath::Max(WeakBodySkinned->Bounds.GetBox().GetSize().Z, 20.0) * 0.80);
					const double MaxLatCm = BustRegion.bValid ? FMath::Min(BustRegion.TorsoHalfWidthCm * 0.92, 17.5) : 18.0;
					BodyBustRoiMask.Init(false, BodyGpu->WorldPositions.Num());
					if (BodyGpu->ValidSectionVertexMask.Num() == BodyGpu->WorldPositions.Num())
					{
						BodyValidSectionMask.Init(false, BodyGpu->ValidSectionVertexMask.Num());
						for (int32 vm = 0; vm < BodyGpu->ValidSectionVertexMask.Num(); ++vm)
						{
							BodyValidSectionMask[vm] = BodyGpu->ValidSectionVertexMask[vm];
						}
					}
					int32 BodyBustHits = 0;
					for (int32 bv = 0; bv < BodyGpu->WorldPositions.Num(); ++bv)
					{
						if (BodyGpu->ValidSectionVertexMask.IsValidIndex(bv) && !BodyGpu->ValidSectionVertexMask[bv]) continue;
						const FVector Rel = BodyGpu->WorldPositions[bv] - CharFrame.Origin;
						const double U = FVector::DotProduct(Rel, CharFrame.UpAxis);
						const double F = FVector::DotProduct(Rel, CharFrame.FwdAxis);
						const double LA = FMath::Abs(FVector::DotProduct(Rel, CharFrame.LeftAxis));
						if (U >= BustLoUp && U <= BustHiUp && F > 0.5 && LA <= MaxLatCm)
						{
							BodyBustRoiMask[bv] = true;
							++BodyBustHits;
						}
					}
					bBuiltBodyBustMask = (BodyBustHits >= 4);
					bTrackBody = bBuiltBodyBustMask || bCaptureWobble;
					if (bCaptureWobble)
					{
						BodyTriIndices = BodyGpu->Indices;
					}
					if (bTrackBody)
					{
						ExpectedBodyActiveLod = BodyGpu->ActiveLOD;
						bExpectedBodyRenderOrder = BodyGpu->bVerticesInRenderOrder;
						bExpectedBodyGpuVram = BodyGpu->bReadFromGpuVram;
					}
				}
				bBuiltBustMask = true;
			}

			// Enforce strict LOD, render-order, source-kind, and vertex-count consistency across consecutive frames
			if (RenderedFrames.Num() > 0 &&
				(ActiveG.WorldPositions.Num() != RenderedFrames[0].Num() ||
				 ActiveG.ActiveLOD != ExpectedActiveLod ||
				 ActiveG.bVerticesInRenderOrder != bExpectedRenderOrder ||
				 ActiveG.bReadFromGpuVram != bExpectedGpuVram))
			{
				bPendingLoopWrap |= bWrappedLoop;
				continue;
			}

			if (ActiveG.bReadFromGpuVram)
			{
				Report.bReadPostDeformerGpuVram = true;
			}

			ClothTemporalJitterInternal::FMultiZoneFrameRef FrameRef;
			FrameRef.RootXf = WeakGarmSkinned->GetComponentTransform();
			FrameRef.PelvisXf = FrameRef.RootXf;
			FrameRef.UpperTorsoXf = FrameRef.RootXf;
			if (WeakBodySkel.IsValid())
			{
				if (PelvisRefBoneIdx != INDEX_NONE)
				{
					FTransform PelvW;
					if (TryGetValidBoneWorldTransform(WeakBodySkel.Get(), PelvisRefBoneIdx, PelvW, /*bAllowRefPoseFallback=*/true))
					{
						FrameRef.PelvisXf = PelvW;
					}
				}
				if (TorsoRefBoneIdx != INDEX_NONE)
				{
					FTransform BoneW;
					if (TryGetValidBoneWorldTransform(WeakBodySkel.Get(), TorsoRefBoneIdx, BoneW, /*bAllowRefPoseFallback=*/true))
					{
						FrameRef.UpperTorsoXf = BoneW;
					}
				}
			}

			const bool bCommitLoopWrap = (bWrappedLoop || bPendingLoopWrap);
			bPendingLoopWrap = false;

			RenderedFrames.Add(ActiveG.WorldPositions);
			RenderedNormals.Add(ActiveG.WorldNormals);
			// Only pair pre-deformer CPU baseline when LOD, vertex-order, and vertex count match ActiveG identically!
			if (bGotCpu &&
				CpuG.ActiveLOD == ActiveG.ActiveLOD &&
				CpuG.bVerticesInRenderOrder == ActiveG.bVerticesInRenderOrder &&
				CpuG.WorldPositions.Num() == ActiveG.WorldPositions.Num())
			{
				CpuFrames.Add(CpuG.WorldPositions);
			}
			if (bTrackBody && BodyGpu &&
				BodyGpu->WorldPositions.Num() == BodyBustRoiMask.Num() &&
				BodyGpu->ActiveLOD == ExpectedBodyActiveLod &&
				BodyGpu->bVerticesInRenderOrder == bExpectedBodyRenderOrder &&
				BodyGpu->bReadFromGpuVram == bExpectedBodyGpuVram)
			{
				BodyFrames.Add(BodyGpu->WorldPositions);
			}
			if (RenderedFrames.Num() == NumJitterFrames)
			{
				NumCpuInJitterWindow = CpuFrames.Num();
				NumBodyInJitterWindow = BodyFrames.Num();
			}
			MultiZoneRefs.Add(FrameRef);
			FrameTimesSec.Add(ElapsedCaptureSec);
			SkipDiscontinuityFrames.Add(bCommitLoopWrap);
			// If this committed frame (or an intervening skipped frame) wrapped the animation clip,
			// the 2nd difference centered on the previous committed frame also straddles the wrap seam!
			if (bCommitLoopWrap && SkipDiscontinuityFrames.Num() >= 2)
			{
				SkipDiscontinuityFrames[SkipDiscontinuityFrames.Num() - 2] = true;
			}
		}

		if (RenderedFrames.Num() < 3)
		{
			Report.Play = PlayStepper.GetStats();
			if (ApplyPlayStepVerdict(Report.Play, Report.bPassed, Report.FailureCode, Report.FailureCodes))
			{
				Report.FailureCodes.AddUnique(TEXT("JITTER_UNREADABLE_GEOMETRY"));
				const FString PlayCode = Report.FailureCode;
				return FailWith(*PlayCode, TEXT("The requested motion did not play through, and fewer than 3 valid frames were captured."));
			}
			return FailWith(TEXT("JITTER_UNREADABLE_GEOMETRY"), TEXT("Captured < 3 valid consecutive geometry frames."));
		}

		// Measure slow wobble over the frames after the jitter window, then drop them so every jitter metric below sees
		// the same frames it always did.
		FClothLowFreqWobbleStats Wobble;
		if (!bCaptureWobble)
		{
			Wobble.Note = Config.bEnableLowFreqWobble
				? TEXT("Body and garment are the same component, so there is no separate skin to measure against.")
				: TEXT("Disabled by bEnableLowFreqWobble.");
		}
		else if (BodyFrames.Num() != RenderedFrames.Num())
		{
			Wobble.Note = TEXT("Body geometry was not readable on every captured frame.");
		}
		else
		{
			const TBitArray<>* WobbleGarmMask = (ValidSectionMask.Num() == RenderedFrames[0].Num()) ? &ValidSectionMask : nullptr;
			const TBitArray<>* WobbleBodyMask = (BodyValidSectionMask.Num() == BodyFrames[0].Num()) ? &BodyValidSectionMask : nullptr;
			Wobble = EvaluateClothLowFreqWobbleFromFrames(
				RenderedFrames,
				(CpuFrames.Num() == RenderedFrames.Num()) ? &CpuFrames : nullptr,
				BodyFrames,
				BodyTriIndices,
				FrameTimesSec,
				Config,
				WobbleGarmMask,
				WobbleBodyMask,
				FMath::Min(NumJitterFrames, RenderedFrames.Num()),
				&SkipDiscontinuityFrames);
			if (Wobble.bEvaluated && WeakBodySkel.IsValid())
			{
				Wobble.WorstLocationBone = FindNearestBoneName(WeakBodySkel.Get(), Wobble.WorstLocationCm);
			}
		}
		if (RenderedFrames.Num() > NumJitterFrames)
		{
			// CPU / body streams can miss frames. Only a stream with no gap in the jitter window lines up frame-for-frame.
			if (NumCpuInJitterWindow == NumJitterFrames) CpuFrames.SetNum(NumJitterFrames);
			else CpuFrames.Reset();
			if (NumBodyInJitterWindow == NumJitterFrames) BodyFrames.SetNum(NumJitterFrames);
			else BodyFrames.Reset();
			RenderedFrames.SetNum(NumJitterFrames);
			RenderedNormals.SetNum(NumJitterFrames);
			MultiZoneRefs.SetNum(NumJitterFrames);
			FrameTimesSec.SetNum(NumJitterFrames);
			TBitArray<> JitterSkip;
			for (int32 f = 0; f < NumJitterFrames; ++f) JitterSkip.Add(SkipDiscontinuityFrames[f]);
			SkipDiscontinuityFrames = MoveTemp(JitterSkip);
		}

		const bool bHasValidNormals = (RenderedNormals.Num() == RenderedFrames.Num() && RenderedNormals[0].Num() == RenderedFrames[0].Num());
		const bool bHasMatchedCpu = (CpuFrames.Num() == RenderedFrames.Num() && CpuFrames[0].Num() == RenderedFrames[0].Num());
		const bool bHasMatchedBody = (bBuiltBodyBustMask && BodyFrames.Num() == RenderedFrames.Num() && BodyFrames[0].Num() == BodyBustRoiMask.Num());

		// Zero out any disabled LOD section vertices from BustRoiMask and pass ValidSectionMask + SkipDiscontinuityFrames!
		if (ValidSectionMask.Num() == BustRoiMask.Num())
		{
			for (int32 v = 0; v < BustRoiMask.Num(); ++v)
			{
				if (!ValidSectionMask[v]) BustRoiMask[v] = false;
			}
		}

		const TBitArray<>* ValidMaskPtr = (ValidSectionMask.Num() == RenderedFrames[0].Num()) ? &ValidSectionMask : nullptr;
		const TBitArray<>* SkipMaskPtr = (SkipDiscontinuityFrames.Num() == RenderedFrames.Num()) ? &SkipDiscontinuityFrames : nullptr;
		const TBitArray<>* BodyValidMaskPtr = (bHasMatchedBody && BodyValidSectionMask.Num() == BodyFrames[0].Num()) ? &BodyValidSectionMask : nullptr;

		ClothTemporalJitterInternal::FSequenceJitterStats FinalStats;
		FClothTemporalJitterReport OutReport = ClothTemporalJitterInternal::EvaluateClothTemporalJitterInternal(
			RenderedFrames,
			bHasValidNormals ? &RenderedNormals : nullptr,
			bHasMatchedCpu ? &CpuFrames : nullptr,
			nullptr,
			bBuiltBustMask ? &BustRoiMask : nullptr,
			Config,
			&FrameTimesSec,
			ValidMaskPtr,
			SkipMaskPtr,
			&MultiZoneRefs,
			(VertRefBlends.Num() == RenderedFrames[0].Num()) ? &VertRefBlends : nullptr,
			bHasMatchedBody ? &BodyFrames : nullptr,
			bHasMatchedBody ? &BodyBustRoiMask : nullptr,
			BodyValidMaskPtr,
			&CharFrame,
			BustRegion.bValid ? &BustRegion : nullptr,
			&FinalStats);

		OutReport.bUsedHardwareRhi = Report.bUsedHardwareRhi;
		OutReport.bSteppedLiveClothSimulation = Report.bSteppedLiveClothSimulation;
		OutReport.bReadPostDeformerGpuVram = Report.bReadPostDeformerGpuVram;
		OutReport.BodyTargetName = Report.BodyTargetName;
		OutReport.GarmentTargetName = Report.GarmentTargetName;
		OutReport.AnimationName = Report.AnimationName;
		OutReport.Play = PlayStepper.GetStats();

		OutReport.LowFreqWobble = Wobble;
		if (Wobble.FailureCodes.Num() > 0)
		{
			for (const FString& Code : Wobble.FailureCodes) OutReport.FailureCodes.AddUnique(Code);
			OutReport.bPassed = false;
			OutReport.FailureCode = OutReport.FailureCodes[0];
			FOpticsVertexOffender Off;
			Off.VertexIndex = Wobble.WorstVertexIndex;
			Off.IssueType = Wobble.FailureCodes[0];
			Off.RegionName = Wobble.WorstLocationBone;
			Off.BoneName = Wobble.WorstLocationBone;
			Off.LocationCm = Wobble.WorstLocationCm;
			Off.SeverityMm = FMath::Max(Wobble.WorstNormalWobbleMm, Wobble.WorstTangentialWobbleMm);
			Off.Detail = FString::Printf(TEXT("Slow wobble over %.1fs: Normal=%.2fmm Tangential=%.2fmm Source=%s near bone %s"),
				Wobble.WindowSec, Wobble.WorstNormalWobbleMm, Wobble.WorstTangentialWobbleMm, *Wobble.Source, *Wobble.WorstLocationBone);
			OutReport.TopOffenders.Add(MoveTemp(Off));
		}

		ApplyPlayStepVerdict(OutReport.Play, OutReport.bPassed, OutReport.FailureCode, OutReport.FailureCodes);

		if (!Config.OptionalDiagnosticStripPngPath.IsEmpty())
		{
			if (ClothTemporalJitterInternal::ComposeJitterStripPng(
				Config.OptionalDiagnosticStripPngPath,
				Config.StripResolution,
				OutReport,
				RenderedFrames.Last(),
				FinalStats.PerVertRmsMm,
				CharFrame,
				FMath::Max(Config.MaxAllowedBustRmsJitterMm * 1.5f, 2.0f)))
			{
				OutReport.DiagnosticStripPngPath = FPaths::ConvertRelativePathToFull(Config.OptionalDiagnosticStripPngPath);
			}
		}

		const FString WobbleLog = Wobble.bEvaluated
			? FString::Printf(TEXT("Normal=%.2fmm Tangential=%.2fmm Drift=%.2fmm Window=%.1fs Gated=%d Src=%s At=%s"),
				Wobble.WorstNormalWobbleMm, Wobble.WorstTangentialWobbleMm, Wobble.P95DriftMm, Wobble.WindowSec,
				Wobble.bGateApplied ? 1 : 0, *Wobble.Source, *Wobble.WorstLocationBone)
			: FString::Printf(TEXT("not evaluated (%s)"), *Wobble.Note);
		OutReport.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — ClothTemporalJitter] %s (%s) Body=%s Garment=%s Anim=%s Frames=%d Verts=%d(Bust=%d) TD=%.2fx RHI=%s LiveCloth=%d GpuVram=%d | BustRMS=%.2fmm(P95=%.2fmm,Peak=%.2fmm,Flip=%.0f%%,DlgPx=%.2fpx) | BodyRMS=%.2fmm(Pk=%.2fmm) CpuRMS=%.2fmm GpuAdded=%.2fmm(Toggles=%d) | NormFlickerP95=%.1fdeg(BustPk=%.1fdeg,GlobPk=%.1fdeg) | Src=%s(BustSrc=%s) Region=%s | SlowWobble: %s"),
			OutReport.bPassed ? TEXT("PASS") : TEXT("FAIL"),
			*OutReport.FailureCode,
			*OutReport.BodyTargetName,
			*OutReport.GarmentTargetName,
			*OutReport.AnimationName,
			OutReport.EvaluatedFrameCount,
			OutReport.AuditedVertexCount,
			OutReport.BustRoiVertexCount,
			OutReport.AppliedTimeDilation,
			OutReport.bUsedHardwareRhi ? TEXT("GPU") : TEXT("CPU"),
			OutReport.bSteppedLiveClothSimulation ? 1 : 0,
			OutReport.bReadPostDeformerGpuVram ? 1 : 0,
			OutReport.BustRmsJitterMm,
			OutReport.BustP95JitterMm,
			OutReport.BustPeakSnapMm,
			OutReport.BustSignFlipChatterRate * 100.0f,
			OutReport.ConversationBustPixelShimmerPx,
			OutReport.BodyBustRmsJitterMm,
			OutReport.BodyBustPeakSnapMm,
			OutReport.PreDeformerBustRmsJitterMm,
			OutReport.GpuDeformerAddedJitterMm,
			OutReport.BustGpuContactToggleCount,
			OutReport.BustNormalFlickerP95Deg,
			OutReport.BustPeakNormalFlickerDeg,
			OutReport.PeakNormalFlickerDeg,
			*OutReport.PrimaryJitterSource,
			*OutReport.BustPrimaryJitterSource,
			*OutReport.WorstJitterRegion,
			*WobbleLog);

		ClothTemporalJitterInternal::PopulateReportJson(OutReport);
		return OutReport;
	}
}

#endif // ADO_WITH_CLOTH_TEMPORAL_JITTER

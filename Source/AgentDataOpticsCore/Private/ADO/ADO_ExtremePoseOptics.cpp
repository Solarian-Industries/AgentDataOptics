// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Pure-C++ Extreme-Pose, Gravity-Inverted Cloth Tenting ("On All Fours"), 90-deg Hip-Flexion Skirt Physics,
// Kneeling-in-Prayer Floor Pooling & Stand-Up Recovery Optics Lens (ZERO UHT macros).

#include "ADO/ADO_ExtremePoseOptics.h"

#if ADO_WITH_EXTREME_POSE_OPTICS

#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Animation/AnimSequenceBase.h"
#include "Animation/AnimSingleNodeInstance.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "Misc/App.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "RHI.h"
#include "ReferenceSkeleton.h"
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "Rendering/SkinWeightVertexBuffer.h"
#include "RenderingThread.h"
#include "SceneInterface.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace ADO_NS
{
	namespace ExtremePoseInternal
	{
		static float PercentileSorted(const TArray<float>& Sorted, float Q)
		{
			if (Sorted.Num() == 0) return 0.0f;
			const float Pos = FMath::Clamp(Q, 0.0f, 1.0f) * static_cast<float>(Sorted.Num() - 1);
			const int32 Lo = FMath::Clamp(FMath::FloorToInt32(Pos), 0, Sorted.Num() - 1);
			const int32 Hi = FMath::Clamp(Lo + 1, 0, Sorted.Num() - 1);
			return FMath::Lerp(Sorted[Lo], Sorted[Hi], Pos - static_cast<float>(Lo));
		}

		struct FPoseBoneSet
		{
			int32 Pelvis = INDEX_NONE;
			int32 SpineMid = INDEX_NONE;
			int32 Neck = INDEX_NONE;
			int32 ThighL = INDEX_NONE;
			int32 ThighR = INDEX_NONE;
			int32 CalfL = INDEX_NONE;
			int32 CalfR = INDEX_NONE;
			int32 FootL = INDEX_NONE;
			int32 FootR = INDEX_NONE;
			int32 HandL = INDEX_NONE;
			int32 HandR = INDEX_NONE;
		};

		static bool IsLeftName(const FString& Low)
		{
			return Low.EndsWith(TEXT("_l")) || Low.EndsWith(TEXT(".l")) || Low.Contains(TEXT("left")) || Low.Contains(TEXT("_l_"));
		}

		static bool IsRightName(const FString& Low)
		{
			return Low.EndsWith(TEXT("_r")) || Low.EndsWith(TEXT(".r")) || Low.Contains(TEXT("right")) || Low.Contains(TEXT("_r_"));
		}

		static void ResolvePoseBones(const FReferenceSkeleton& RefSkel, FPoseBoneSet& Out)
		{
			Out = FPoseBoneSet();
			for (int32 b = 0; b < RefSkel.GetRawBoneNum(); ++b)
			{
				const FString Low = RefSkel.GetBoneName(b).ToString().ToLower();
				if (Low.Contains(TEXT("twist")) || Low.Contains(TEXT("ik_")) || Low.Contains(TEXT("vb_")) || Low.Contains(TEXT("corr"))) continue;
				if (Out.Pelvis == INDEX_NONE && (Low.Contains(TEXT("pelvis")) || Low.Contains(TEXT("hips")))) Out.Pelvis = b;
				if (Low == TEXT("spine_04") || Low == TEXT("spine_03") || Low == TEXT("spine2")) Out.SpineMid = b;
				if (Out.Neck == INDEX_NONE && (Low.Contains(TEXT("neck")) || Low.Contains(TEXT("head")))) Out.Neck = b;
				if (Low.Contains(TEXT("thigh")) || Low.Contains(TEXT("upleg")) || Low.Contains(TEXT("upperleg")))
				{
					if (Out.ThighL == INDEX_NONE && IsLeftName(Low)) Out.ThighL = b;
					else if (Out.ThighR == INDEX_NONE && IsRightName(Low)) Out.ThighR = b;
				}
				if (Low.Contains(TEXT("calf")) || Low.Contains(TEXT("shin")) || Low.Contains(TEXT("lowerleg")) ||
					(Low.Contains(TEXT("leg")) && !Low.Contains(TEXT("upleg")) && !Low.Contains(TEXT("upperleg"))))
				{
					if (Out.CalfL == INDEX_NONE && IsLeftName(Low)) Out.CalfL = b;
					else if (Out.CalfR == INDEX_NONE && IsRightName(Low)) Out.CalfR = b;
				}
				if (Low.Contains(TEXT("foot")) || Low.Contains(TEXT("ankle")))
				{
					if (Out.FootL == INDEX_NONE && IsLeftName(Low)) Out.FootL = b;
					else if (Out.FootR == INDEX_NONE && IsRightName(Low)) Out.FootR = b;
				}
				if (Low.Contains(TEXT("hand")) && !Low.Contains(TEXT("thumb")) && !Low.Contains(TEXT("index")) &&
					!Low.Contains(TEXT("middle")) && !Low.Contains(TEXT("ring")) && !Low.Contains(TEXT("pinky")))
				{
					if (Out.HandL == INDEX_NONE && IsLeftName(Low)) Out.HandL = b;
					else if (Out.HandR == INDEX_NONE && IsRightName(Low)) Out.HandR = b;
				}
			}
			if (Out.SpineMid == INDEX_NONE) Out.SpineMid = Out.Neck;
		}

		static bool IsArmOrHeadBoneName(const FString& Low)
		{
			return Low.Contains(TEXT("arm")) || Low.Contains(TEXT("hand")) || Low.Contains(TEXT("wrist")) ||
				Low.Contains(TEXT("finger")) || Low.Contains(TEXT("thumb")) || Low.Contains(TEXT("index")) ||
				Low.Contains(TEXT("middle")) || Low.Contains(TEXT("ring")) || Low.Contains(TEXT("pinky")) ||
				Low.Contains(TEXT("clavicle")) || Low.Contains(TEXT("shoulder")) || Low.Contains(TEXT("head")) ||
				Low.Contains(TEXT("neck")) || Low.Contains(TEXT("face")) || Low.Contains(TEXT("jaw"));
		}

		static bool IsFootOrToeBoneName(const FString& Low)
		{
			return Low.Contains(TEXT("foot")) || Low.Contains(TEXT("ankle")) ||
				Low.Contains(TEXT("ball")) || Low.Contains(TEXT("toe"));
		}

		static bool HasBoundedToken(const FString& Low, const TCHAR* Tok)
		{
			const int32 TokLen = FCString::Strlen(Tok);
			int32 Pos = Low.Find(Tok, ESearchCase::CaseSensitive, ESearchDir::FromStart, 0);
			while (Pos != INDEX_NONE)
			{
				const bool bLeftOk = (Pos == 0) || !FChar::IsAlpha(Low[Pos - 1]);
				const int32 EndIdx = Pos + TokLen;
				const bool bRightOk = (EndIdx >= Low.Len()) || !FChar::IsAlpha(Low[EndIdx]);
				if (bLeftOk && bRightOk) return true;
				Pos = Low.Find(Tok, ESearchCase::CaseSensitive, ESearchDir::FromStart, Pos + 1);
			}
			return false;
		}

		static bool IsPalmOrFingerBoneName(const FString& Low, bool bWantLeft)
		{
			if (bWantLeft ? !IsLeftName(Low) : !IsRightName(Low)) return false;
			if (Low.Contains(TEXT("thumb")) || Low.Contains(TEXT("arm")) || Low.Contains(TEXT("wrist"))) return false;
			return Low.Contains(TEXT("hand")) || Low.Contains(TEXT("index")) || Low.Contains(TEXT("middle")) ||
				HasBoundedToken(Low, TEXT("ring")) || Low.Contains(TEXT("handring")) || Low.Contains(TEXT("fingerring")) ||
				Low.Contains(TEXT("pinky")) || Low.Contains(TEXT("metacarpal")) || Low.Contains(TEXT("finger"));
		}

		static bool IsThumbBoneName(const FString& Low, bool bWantLeft)
		{
			if (bWantLeft ? !IsLeftName(Low) : !IsRightName(Low)) return false;
			return Low.Contains(TEXT("thumb"));
		}

		static void BuildBonePredicateVertexMask(
			const USkinnedAsset* Asset,
			int32 RequestedLod,
			TFunctionRef<bool(const FString&)> BonePred,
			TBitArray<>& OutMask,
			float WeightThreshold = 0.45f)
		{
			OutMask.Empty();
			const USkeletalMesh* SM = Cast<USkeletalMesh>(Asset);
			if (!IsValid(SM)) return;
			const FSkeletalMeshRenderData* RD = SM->GetResourceForRendering();
			if (!RD || RD->LODRenderData.Num() == 0) return;
			const int32 LodIdx = FMath::Clamp(RequestedLod, 0, RD->LODRenderData.Num() - 1);
			const FSkeletalMeshLODRenderData& LodData = RD->LODRenderData[LodIdx];
			const uint32 NumV = LodData.GetNumVertices();
			if (NumV == 0 || !IsSkinWeightsCPUAccessible(&LodData.SkinWeightVertexBuffer, NumV)) return;

			const FReferenceSkeleton& Ref = SM->GetRefSkeleton();
			TBitArray<> MatchedBone(false, Ref.GetRawBoneNum());
			bool bAnyBone = false;
			for (int32 b = 0; b < Ref.GetRawBoneNum(); ++b)
			{
				if (BonePred(Ref.GetBoneName(b).ToString().ToLower()))
				{
					MatchedBone[b] = true;
					bAnyBone = true;
				}
			}
			if (!bAnyBone) return;

			OutMask.Init(false, static_cast<int32>(NumV));
			for (const FSkelMeshRenderSection& Sec : LodData.RenderSections)
			{
				const uint32 EndV = FMath::Min(NumV, Sec.BaseVertexIndex + Sec.NumVertices);
				for (uint32 v = Sec.BaseVertexIndex; v < EndV; ++v)
				{
					float SumW = 0.0f;
					const uint32 MaxInf = LodData.SkinWeightVertexBuffer.GetMaxBoneInfluences();
					for (uint32 inf = 0; inf < MaxInf; ++inf)
					{
						const uint16 RawW = LodData.SkinWeightVertexBuffer.GetBoneWeight(v, inf);
						if (RawW == 0) continue;
						const int32 LocIdx = LodData.SkinWeightVertexBuffer.GetBoneIndex(v, inf);
						if (Sec.BoneMap.IsValidIndex(LocIdx))
						{
							const int32 SkelBone = Sec.BoneMap[LocIdx];
							if (MatchedBone.IsValidIndex(SkelBone) && MatchedBone[SkelBone])
							{
								SumW += static_cast<float>(RawW) / 65535.0f;
							}
						}
					}
					if (SumW >= WeightThreshold)
					{
						OutMask[static_cast<int32>(v)] = true;
					}
				}
			}
		}

		static void BuildArmOrHeadVertexMask(const USkinnedAsset* Asset, int32 RequestedLod, TBitArray<>& OutMask)
		{
			BuildBonePredicateVertexMask(Asset, RequestedLod, [](const FString& Low) { return IsArmOrHeadBoneName(Low); }, OutMask, 0.45f);
		}

		static float AngleDegBetween(const FVector& A, const FVector& B)
		{
			const FVector NA = A.GetSafeNormal();
			const FVector NB = B.GetSafeNormal();
			if (NA.IsNearlyZero() || NB.IsNearlyZero()) return 0.0f;
			return static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(NA, NB), -1.0, 1.0))));
		}

		struct FSimpleTriGrid
		{
			struct FTri { FVector P0, P1, P2, OutN; bool bNearHemOrFloor = false; };
			TArray<FTri> Tris;
			TMap<FIntVector, TArray<int32, TInlineAllocator<8>>> Cells;
			FVector Origin = FVector::ZeroVector;
			double CellSizeCm = 3.5;

			void Build(
				const FActualGpuMeshReadbackData& Mesh,
				const FVector& InOrigin,
				double InCellCm = 3.5,
				const TBitArray<>* HemNeighborVerts = nullptr,
				double FloorPoolMaxZ = -DBL_MAX)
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
					if ((CMax.X - CMin.X) > 24 || (CMax.Y - CMin.Y) > 24 || (CMax.Z - CMin.Z) > 24) continue;
					for (int32 cz = CMin.Z; cz <= CMax.Z; ++cz)
						for (int32 cy = CMin.Y; cy <= CMax.Y; ++cy)
							for (int32 cx = CMin.X; cx <= CMax.X; ++cx)
								Cells.FindOrAdd(FIntVector(cx, cy, cz)).Add(TIdx);
				}
			}

			// Returns true if query point BP (with outward normal BN) has a same-facing shell triangle strictly behind it
			// within [-1.80 cm .. -0.15 cm] and NO outer shell triangle outside it within [-0.15 cm .. +6.0 cm].
			// When bIgnoreHemOrFloorTris is true (used for bare foot/ankle/toe vertices), triangles along the open bottom
			// hem border or resting flat in the floor pool do not count as submerged pokes, while interior non-hem garment
			// triangles pierced by a foot still fail.
			bool IsBodyPointPokingOutOfGarment(const FVector& BP, const FVector& BN, float& OutPenDepthMm, bool bIgnoreHemOrFloorTris = false) const
			{
				OutPenDepthMm = 0.0f;
				if (Tris.Num() == 0 || BN.IsNearlyZero()) return false;
				TSet<int32> Tested;
				bool bHasOuter = false;
				bool bHasSubmerged = false;
				double DeepestNegCm = 0.0;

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

				for (int32 step = -1; step <= 2; ++step)
				{
					const FVector SRel = (BP + BN * (static_cast<double>(step) * 1.5)) - Origin;
					const FIntVector C(FMath::FloorToInt(SRel.X / CellSizeCm), FMath::FloorToInt(SRel.Y / CellSizeCm), FMath::FloorToInt(SRel.Z / CellSizeCm));
					for (int32 dz = -1; dz <= 1; ++dz)
					{
						for (int32 dy = -1; dy <= 1; ++dy)
						{
							for (int32 dx = -1; dx <= 1; ++dx)
							{
								if (const auto* Bucket = Cells.Find(C + FIntVector(dx, dy, dz)))
								{
									for (int32 TIdx : *Bucket)
									{
										bool bSeen = false;
										Tested.Add(TIdx, &bSeen);
										if (bSeen) continue;
										const FTri& GT = Tris[TIdx];
										if (FVector::DotProduct(GT.OutN, BN) < 0.50) continue;
										double HitT = 0.0;
										if (!RayTri(BP, BN, GT, HitT)) continue;
										if (HitT >= -0.15 && HitT <= 6.0) { bHasOuter = true; break; }
										if (HitT < -0.15 && HitT >= -1.80 && !(bIgnoreHemOrFloorTris && GT.bNearHemOrFloor))
										{
											bHasSubmerged = true;
											DeepestNegCm = FMath::Min(DeepestNegCm, HitT);
										}
									}
								}
								if (bHasOuter) break;
							}
							if (bHasOuter) break;
						}
						if (bHasOuter) break;
					}
					if (bHasOuter) break;
				}
				if (bHasSubmerged && !bHasOuter)
				{
					OutPenDepthMm = static_cast<float>(-DeepestNegCm * 10.0);
					return true;
				}
				return false;
			}
		};

		static void PopulateReportJson(FExtremePoseOpticsReport& Report)
		{
			TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
			Root->SetBoolField(TEXT("passed"), Report.bPassed);
			Root->SetBoolField(TEXT("used_hardware_rhi"), Report.bUsedHardwareRhi);
			Root->SetBoolField(TEXT("stepped_live_cloth_simulation"), Report.bSteppedLiveClothSimulation);
			Root->SetBoolField(TEXT("used_gpu_vram_checkpoints"), Report.bUsedGpuVramCheckpoints);
			Root->SetStringField(TEXT("body_target"), Report.BodyTargetName);
			Root->SetStringField(TEXT("garment_target"), Report.GarmentTargetName);
			Root->SetStringField(TEXT("animation_name"), Report.AnimationName);
			Root->SetStringField(TEXT("applied_garment_style"), Report.AppliedGarmentStyle);
			Root->SetStringField(TEXT("failure_code"), Report.FailureCode);
			TArray<TSharedPtr<FJsonValue>> CodesArr;
			for (const FString& C : Report.FailureCodes) CodesArr.Add(MakeShared<FJsonValueString>(C));
			Root->SetArrayField(TEXT("failure_codes"), CodesArr);
			Root->SetNumberField(TEXT("evaluated_checkpoint_count"), Report.EvaluatedCheckpointCount);
			Root->SetNumberField(TEXT("detected_floor_z_cm"), Report.DetectedFloorZCm);
			Root->SetNumberField(TEXT("peak_torso_pitch_from_up_deg"), Report.PeakTorsoPitchFromUpDeg);
			Root->SetNumberField(TEXT("peak_hip_flexion_deg"), Report.PeakHipFlexionDeg);
			Root->SetNumberField(TEXT("peak_knee_flexion_deg"), Report.PeakKneeFlexionDeg);
			Root->SetBoolField(TEXT("reached_gravity_inverted_phase"), Report.bReachedGravityInvertedPhase);
			Root->SetBoolField(TEXT("reached_floor_contact_kneel_phase"), Report.bReachedFloorContactKneelPhase);
			Root->SetBoolField(TEXT("reached_quadruped_hand_support_phase"), Report.bReachedQuadrupedHandSupportPhase);
			Root->SetBoolField(TEXT("reached_standup_recovery_phase"), Report.bReachedStandUpRecoveryPhase);
			Root->SetNumberField(TEXT("peak_bodice_gravity_tent_drop_mm"), Report.PeakBodiceGravityTentDropMm);
			Root->SetNumberField(TEXT("min_rear_hem_gravity_drop_deg"), Report.MinRearHemGravityDropDeg);
			Root->SetNumberField(TEXT("peak_informational_rear_skirt_exposure_mm"), Report.PeakInformationalRearSkirtExposureMm);
			Root->SetNumberField(TEXT("peak_pelvis_fold_balloon_delta_mm"), Report.PeakPelvisFoldBalloonDeltaMm);
			float PeakPelvisGravityDrapeDropMm = 0.0f;
			for (const FExtremePoseCheckpointSample& Cp : Report.Checkpoints)
			{
				PeakPelvisGravityDrapeDropMm = FMath::Max(PeakPelvisGravityDrapeDropMm, Cp.PelvisGravityDrapeDropMm);
			}
			Root->SetNumberField(TEXT("peak_pelvis_gravity_drape_drop_mm"), PeakPelvisGravityDrapeDropMm);
			Root->SetNumberField(TEXT("peak_posterior_pelvis_shelf_mm"), Report.PeakPosteriorPelvisShelfMm);
			Root->SetNumberField(TEXT("worst_floor_submergence_mm"), Report.WorstFloorSubmergenceMm);
			Root->SetNumberField(TEXT("peak_floor_pool_spread_cm"), Report.PeakFloorPoolSpreadCm);
			Root->SetNumberField(TEXT("peak_seat_or_thigh_poke_vert_count"), Report.PeakSeatOrThighPokeVertCount);
			Root->SetNumberField(TEXT("peak_upper_torso_or_axilla_poke_vert_count"), Report.PeakUpperTorsoOrAxillaPokeVertCount);
			Root->SetNumberField(TEXT("peak_knee_or_shin_poke_vert_count"), Report.PeakKneeOrShinPokeVertCount);
			Root->SetNumberField(TEXT("standup_peak_hem_snap_mm"), Report.StandUpPeakHemSnapMm);
			Root->SetNumberField(TEXT("post_standup_residual_hem_rise_mm"), Report.PostStandUpResidualHemRiseMm);
			Root->SetNumberField(TEXT("peak_quadruped_hand_floor_gap_mm"), Report.PeakQuadrupedHandFloorGapMm);
			Root->SetNumberField(TEXT("peak_quadruped_thumb_below_palm_mm"), Report.PeakQuadrupedThumbBelowPalmMm);
			Root->SetNumberField(TEXT("peak_floor_hem_self_intersection_count"), Report.PeakFloorHemSelfIntersectionCount);
			TArray<TSharedPtr<FJsonValue>> OffArr;
			for (const FOpticsVertexOffender& Off : Report.TopOffenders)
			{
				TSharedRef<FJsonObject> JO = MakeShared<FJsonObject>();
				JO->SetNumberField(TEXT("vertex_index"), Off.VertexIndex);
				JO->SetNumberField(TEXT("frame_index"), Off.FrameIndex);
				JO->SetStringField(TEXT("issue_type"), Off.IssueType);
				JO->SetStringField(TEXT("region"), Off.RegionName);
				JO->SetNumberField(TEXT("severity_mm"), Off.SeverityMm);
				JO->SetNumberField(TEXT("x_cm"), Off.LocationCm.X);
				JO->SetNumberField(TEXT("y_cm"), Off.LocationCm.Y);
				JO->SetNumberField(TEXT("z_cm"), Off.LocationCm.Z);
				JO->SetStringField(TEXT("detail"), Off.Detail);
				OffArr.Add(MakeShared<FJsonValueObject>(JO));
			}
			Root->SetArrayField(TEXT("top_offenders"), OffArr);
			Root->SetStringField(TEXT("diagnostic_strip_png_path"), Report.DiagnosticStripPngPath);
			TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Report.SummaryJson);
			FJsonSerializer::Serialize(Root, Writer);
		}

		static bool ComposeExtremePoseStripPng(
			const FString& OutputPath,
			int32 PanelRes,
			const FExtremePoseOpticsReport& Report,
			const TArray<FVector> SnapBody[3],
			const TArray<FVector> SnapGarm[3],
			const FVector& SideAxis,
			double FloorZ)
		{
			const int32 Res = FMath::Clamp(PanelRes, 192, 640);
			const int32 HeaderH = 28, FooterH = 42;
			const int32 W = Res * 4, H = HeaderH + Res + FooterH;
			TArray<FColor> Canvas;
			Canvas.Init(FColor(16, 19, 25, 255), W * H);
			for (int32 y = 0; y < HeaderH; ++y)
				for (int32 x = 0; x < W; ++x)
					Canvas[y * W + x] = FColor(26, 30, 38, 255);

			const FVector UpW = FVector::UpVector;
			FVector FwdW = SideAxis.GetSafeNormal();
			if (FwdW.IsNearlyZero()) FwdW = FVector::RightVector;

			auto PlotSide = [&](int32 PanelIdx, const TArray<FVector>& BodyPts, const TArray<FVector>& GarmPts)
			{
				const int32 X0 = PanelIdx * Res;
				FBox B(ForceInit);
				for (const FVector& P : BodyPts) if (!P.ContainsNaN()) B += P;
				for (const FVector& P : GarmPts) if (!P.ContainsNaN()) B += P;
				if (!B.IsValid) return;
				const FVector Ctr = B.GetCenter();
				const double HalfS = FMath::Max(B.GetExtent().GetMax() * 1.18, 28.0);
				const double PxPerCm = static_cast<double>(Res - 20) / (2.0 * HalfS);
				const int32 CX = X0 + Res / 2;
				const int32 CY = HeaderH + Res / 2;

				// Draw FloorZ horizontal reference line in green/cyan
				const int32 FloorPY = FMath::Clamp(CY - FMath::RoundToInt((FloorZ - Ctr.Z) * PxPerCm), HeaderH + 4, HeaderH + Res - 4);
				DrawLineSegment(Canvas, W, H, X0 + 4, FloorPY, X0 + Res - 5, FloorPY, FColor(70, 210, 145, 255), 1);

				auto DrawCloud = [&](const TArray<FVector>& Pts, const FColor& Col, bool bHighlightBelowFloor)
				{
					const int32 Step = FMath::Max(1, Pts.Num() / 8000);
					for (int32 i = 0; i < Pts.Num(); i += Step)
					{
						const FVector& P = Pts[i];
						if (P.ContainsNaN()) continue;
						const FVector Rel = P - Ctr;
						const int32 PX = FMath::Clamp(CX + FMath::RoundToInt(FVector::DotProduct(Rel, FwdW) * PxPerCm), X0 + 2, X0 + Res - 3);
						const int32 PY = FMath::Clamp(CY - FMath::RoundToInt(FVector::DotProduct(Rel, UpW) * PxPerCm), HeaderH + 2, HeaderH + Res - 3);
						const FColor UseCol = (bHighlightBelowFloor && P.Z < FloorZ - 0.8) ? FColor(255, 65, 65, 255) : Col;
						Canvas[PY * W + PX] = UseCol;
					}
				};
				DrawCloud(BodyPts, FColor(210, 170, 142, 255), false);
				DrawCloud(GarmPts, FColor(95, 195, 255, 255), true);
			};

			PlotSide(0, SnapBody[0], SnapGarm[0]);
			if (Report.PeakPosteriorPelvisShelfMm > 0.5f)
			{
				const FColor ShelfCol = Report.FailureCodes.Contains(TEXT("EXTREME_POSE_REAR_PELVIS_SHELF_OVERHANG"))
					? FColor(255, 86, 86, 255)
					: FColor(120, 230, 175, 255);
				DrawBitmapText(Canvas, W, H,
					FString::Printf(TEXT("REAR SHELF: %.0fMM"), Report.PeakPosteriorPelvisShelfMm),
					8, HeaderH + 6, ShelfCol, 1);
			}
			PlotSide(1, SnapBody[1], SnapGarm[1]);
			PlotSide(2, SnapBody[2], SnapGarm[2]);

			// Panel 4: Multi-phase trajectory graph (Yellow = TorsoPitch/90, Cyan = TentDrop/25mm, Red = FloorSub/25mm)
			{
				const int32 X0 = Res * 3;
				const int32 GX0 = X0 + 16, GX1 = X0 + Res - 14;
				const int32 GY0 = HeaderH + 20, GY1 = HeaderH + Res - 20;
				DrawRectOutline(Canvas, W, H, GX0, GY0, GX1, GY1, FColor(56, 64, 78, 255), 1);
				const int32 N = Report.Checkpoints.Num();
				if (N >= 2)
				{
					auto PlotSeries = [&](TFunctionRef<float(const FExtremePoseCheckpointSample&)> Getter, float ScaleMax, const FColor& Col)
					{
						for (int32 i = 0; i + 1 < N; ++i)
						{
							const int32 PX0 = GX0 + FMath::RoundToInt((static_cast<float>(i) / static_cast<float>(N - 1)) * static_cast<float>(GX1 - GX0));
							const int32 PX1 = GX0 + FMath::RoundToInt((static_cast<float>(i + 1) / static_cast<float>(N - 1)) * static_cast<float>(GX1 - GX0));
							const int32 PY0 = GY1 - FMath::RoundToInt(FMath::Clamp(Getter(Report.Checkpoints[i]) / ScaleMax, 0.0f, 1.0f) * static_cast<float>(GY1 - GY0));
							const int32 PY1 = GY1 - FMath::RoundToInt(FMath::Clamp(Getter(Report.Checkpoints[i + 1]) / ScaleMax, 0.0f, 1.0f) * static_cast<float>(GY1 - GY0));
							DrawLineSegment(Canvas, W, H, PX0, PY0, PX1, PY1, Col, 2);
						}
					};
					PlotSeries([](const FExtremePoseCheckpointSample& S) { return S.TorsoPitchFromUpDeg; }, 100.0f, FColor(255, 215, 75, 255));
					PlotSeries([](const FExtremePoseCheckpointSample& S) { return S.BodiceGravityTentDropMm; }, 35.0f, FColor(88, 210, 255, 255));
					PlotSeries([](const FExtremePoseCheckpointSample& S) { return S.FloorSubmergenceMm; }, 35.0f, FColor(255, 82, 82, 255));
				}
				DrawBitmapText(Canvas, W, H, TEXT("Y=PITCH C=TENT R=FLRSUB"), GX0 + 4, HeaderH + 6, FColor(215, 224, 236, 255), 1);
			}

			for (int32 p = 0; p < 4; ++p)
				DrawRectOutline(Canvas, W, H, p * Res, HeaderH, (p + 1) * Res - 1, HeaderH + Res - 1, FColor(58, 66, 82, 255), 1);
			DrawBitmapText(Canvas, W, H, TEXT("1: PEAK PITCH / ALL4S"), 8, 8, FColor(240, 244, 250, 255), 1);
			DrawBitmapText(Canvas, W, H, TEXT("2: KNEEL / FLOOR POOL"), Res + 8, 8, FColor(240, 244, 250, 255), 1);
			DrawBitmapText(Canvas, W, H, TEXT("3: STANDUP RECOVERY"), Res * 2 + 8, 8, FColor(255, 215, 120, 255), 1);
			DrawBitmapText(Canvas, W, H, TEXT("4: PHASE TRAJECTORY"), Res * 3 + 8, 8, FColor(120, 235, 255, 255), 1);

			const FString Footer = FString::Printf(
				TEXT("EXTREME POSE %s (%s) | PITCH=%.0fDEG HIP=%.0fDEG | TENT=%.1fMM SHELF=%.1fMM FLRSUB=%.1fMM SNAP=%.1fMM POKE=%d/%d/%d"),
				Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
				*Report.FailureCode,
				Report.PeakTorsoPitchFromUpDeg,
				Report.PeakHipFlexionDeg,
				Report.PeakBodiceGravityTentDropMm,
				Report.PeakPosteriorPelvisShelfMm,
				Report.WorstFloorSubmergenceMm,
				Report.StandUpPeakHemSnapMm,
				Report.PeakSeatOrThighPokeVertCount,
				Report.PeakUpperTorsoOrAxillaPokeVertCount,
				Report.PeakKneeOrShinPokeVertCount);
			DrawBitmapText(Canvas, W, H, Footer, 10, HeaderH + Res + 14,
				Report.bPassed ? FColor(84, 232, 136, 255) : FColor(255, 96, 96, 255), 1);

			const FString FullPath = FPaths::ConvertRelativePathToFull(OutputPath);
			IFileManager::Get().MakeDirectory(*FPaths::GetPath(FullPath), true);
			return SaveColorBufferToPng(FullPath, W, H, Canvas);
		}
	}

	FExtremePoseOpticsReport EvaluateExtremePoseFromCheckpoints(
		const TArray<FExtremePoseCheckpointSample>& Checkpoints,
		float BaselinePelvisHeightCm,
		float BaselineHemAboveFloorCm,
		bool bHasRearSkirtExtensionAtPitch,
		const FExtremePoseOpticsConfig& Config)
	{
		FExtremePoseOpticsReport Report;
		Report.AppliedGarmentStyle = Config.GarmentStyle.IsEmpty() ? TEXT("tunic") : Config.GarmentStyle.ToLower();
		Report.BaselinePelvisHeightCm = BaselinePelvisHeightCm;
		Report.BaselineHemAboveFloorCm = BaselineHemAboveFloorCm;
		Report.Checkpoints = Checkpoints;
		Report.EvaluatedCheckpointCount = Checkpoints.Num();
		if (Checkpoints.Num() < 2)
		{
			Report.bPassed = false;
			Report.FailureCode = TEXT("EXTREME_POSE_UNREADABLE_GEOMETRY");
			Report.FailureCodes.AddUnique(Report.FailureCode);
			ExtremePoseInternal::PopulateReportJson(Report);
			return Report;
		}

		const bool bIsLooseUpper = !Report.AppliedGarmentStyle.Equals(TEXT("fitted"), ESearchCase::IgnoreCase);
		bool bSawLowCrouchTrough = false;
		int32 LowestPelvisIdx = 0;
		float LowestPelvisH = Checkpoints[0].PelvisHeightAboveFloorCm;
		for (int32 i = 0; i < Checkpoints.Num(); ++i)
		{
			const FExtremePoseCheckpointSample& S = Checkpoints[i];
			Report.PeakTorsoPitchFromUpDeg = FMath::Max(Report.PeakTorsoPitchFromUpDeg, S.TorsoPitchFromUpDeg);
			Report.PeakHipFlexionDeg = FMath::Max(Report.PeakHipFlexionDeg, S.MaxHipFlexionDeg);
			Report.PeakKneeFlexionDeg = FMath::Max(Report.PeakKneeFlexionDeg, S.MaxKneeFlexionDeg);
			Report.PeakInformationalRearSkirtExposureMm = FMath::Max(Report.PeakInformationalRearSkirtExposureMm, S.RearSkirtExposureRiseMm);
			Report.WorstFloorSubmergenceMm = FMath::Max(Report.WorstFloorSubmergenceMm, S.FloorSubmergenceMm);
			Report.PeakFloorPoolSpreadCm = FMath::Max(Report.PeakFloorPoolSpreadCm, S.FloorPoolSpreadCm);
			Report.PeakSeatOrThighPokeVertCount = FMath::Max(Report.PeakSeatOrThighPokeVertCount, S.SeatOrThighPokeVertCount);
			Report.PeakUpperTorsoOrAxillaPokeVertCount = FMath::Max(Report.PeakUpperTorsoOrAxillaPokeVertCount, S.UpperTorsoOrAxillaPokeVertCount);
			Report.PeakKneeOrShinPokeVertCount = FMath::Max(Report.PeakKneeOrShinPokeVertCount, S.KneeOrShinPokeVertCount);
			Report.PeakFloorHemSelfIntersectionCount = FMath::Max(Report.PeakFloorHemSelfIntersectionCount, S.FloorHemSelfIntersectionCount);
			if (S.bQuadrupedHandsLowered)
			{
				Report.bReachedQuadrupedHandSupportPhase = true;
				Report.PeakQuadrupedHandFloorGapMm = FMath::Max(Report.PeakQuadrupedHandFloorGapMm, S.QuadrupedHandFloorGapMm);
				Report.PeakQuadrupedThumbBelowPalmMm = FMath::Max(Report.PeakQuadrupedThumbBelowPalmMm, S.QuadrupedThumbBelowPalmMm);
			}

			if (S.TorsoPitchFromUpDeg >= Config.MinTorsoPitchForGravityTentDeg && S.bTorsoFacingDown)
			{
				Report.bReachedGravityInvertedPhase = true;
				Report.PeakBodiceGravityTentDropMm = FMath::Max(Report.PeakBodiceGravityTentDropMm, S.BodiceGravityTentDropMm);
			}
			if (S.TorsoPitchFromUpDeg >= 45.0f || S.MaxHipFlexionDeg >= 70.0f)
			{
				Report.MinRearHemGravityDropDeg = FMath::Min(Report.MinRearHemGravityDropDeg, S.RearHemGravityDropDeg);
				Report.PeakPosteriorPelvisShelfMm = FMath::Max(Report.PeakPosteriorPelvisShelfMm, S.PosteriorPelvisShelfOverhangMm);
			}
			// On a gravity-inverted loose tunic/robe (TorsoPitch >= MinPitch & TorsoFacingDown), +TorsoFwd points
			// straight down (-WorldZ), so downward fabric sag at belly/pelvis is honest gravity drape rather than a
			// rigid pelvis collider ballooning forward! Only score collider ballooning on non-inverted poses or fitted garments.
			const bool bGravityAlignedLoosePelvisDrape =
				bIsLooseUpper && S.bTorsoFacingDown && (S.TorsoPitchFromUpDeg >= Config.MinTorsoPitchForGravityTentDeg);
			if (S.MaxHipFlexionDeg >= 70.0f && !bGravityAlignedLoosePelvisDrape)
			{
				Report.PeakPelvisFoldBalloonDeltaMm = FMath::Max(Report.PeakPelvisFoldBalloonDeltaMm, S.PelvisFoldBalloonDeltaMm);
			}
			if (S.MaxKneeFlexionDeg >= 95.0f || (BaselinePelvisHeightCm > 30.0f && S.PelvisHeightAboveFloorCm <= BaselinePelvisHeightCm * 0.68f))
			{
				Report.bReachedFloorContactKneelPhase = true;
				bSawLowCrouchTrough = true;
			}
			if (S.PelvisHeightAboveFloorCm < LowestPelvisH)
			{
				LowestPelvisH = S.PelvisHeightAboveFloorCm;
				LowestPelvisIdx = i;
			}
		}

		// Stand-up recovery phase: after lowest crouched/kneeling trough, pelvis rises back to >= 82% of upright height!
		// Normalize hem height by PelvisDeltaCm so small end-of-clip root height differences never false-fire snag rise!
		if (bSawLowCrouchTrough && BaselinePelvisHeightCm > 30.0f)
		{
			for (int32 i = LowestPelvisIdx + 1; i < Checkpoints.Num(); ++i)
			{
				const FExtremePoseCheckpointSample& S = Checkpoints[i];
				Report.StandUpPeakHemSnapMm = FMath::Max(Report.StandUpPeakHemSnapMm, S.HemTransitionSnapMm);
				if (S.PelvisHeightAboveFloorCm >= BaselinePelvisHeightCm * 0.82f)
				{
					Report.bReachedStandUpRecoveryPhase = true;
					const float PelvisDeltaCm = S.PelvisHeightAboveFloorCm - BaselinePelvisHeightCm;
					const float CompensatedHemRiseMm = ((S.HemMeanAboveFloorCm - PelvisDeltaCm) - BaselineHemAboveFloorCm) * 10.0f;
					Report.PostStandUpResidualHemRiseMm = FMath::Max(0.0f, CompensatedHemRiseMm);
				}
			}
		}

		if (bIsLooseUpper && Report.bReachedGravityInvertedPhase &&
			Config.MinExpectedLooseGravityTentMm > 0.0f &&
			Report.PeakBodiceGravityTentDropMm < Config.MinExpectedLooseGravityTentMm)
		{
			Report.FailureCodes.AddUnique(TEXT("BODICE_GRAVITY_TENTING_FROZEN_BY_ANIMDRIVE"));
		}
		if (bHasRearSkirtExtensionAtPitch &&
			(Report.PeakTorsoPitchFromUpDeg >= 45.0f || Report.PeakHipFlexionDeg >= 70.0f) &&
			Config.MinExpectedRearHemDropDeg > 0.0f &&
			Report.MinRearHemGravityDropDeg < Config.MinExpectedRearHemDropDeg)
		{
			Report.FailureCodes.AddUnique(TEXT("SKIRT_STIFF_BOARD_GRAVITY_DEFY"));
		}
		if ((Report.PeakTorsoPitchFromUpDeg >= 45.0f || Report.PeakHipFlexionDeg >= 70.0f) &&
			Config.MaxAllowedPosteriorPelvisShelfMm > 0.0f &&
			Report.PeakPosteriorPelvisShelfMm > Config.MaxAllowedPosteriorPelvisShelfMm)
		{
			Report.FailureCodes.AddUnique(TEXT("EXTREME_POSE_REAR_PELVIS_SHELF_OVERHANG"));
		}
		if (Report.PeakSeatOrThighPokeVertCount >= 3)
		{
			Report.FailureCodes.AddUnique(TEXT("EXTREME_POSE_SEAT_OR_THIGH_POKE_THROUGH"));
		}
		if (Report.PeakUpperTorsoOrAxillaPokeVertCount >= 3)
		{
			Report.FailureCodes.AddUnique(TEXT("EXTREME_POSE_UPPER_TORSO_OR_AXILLA_POKE_THROUGH"));
		}
		if (Report.PeakHipFlexionDeg >= 70.0f &&
			Config.MaxAllowedPelvisBalloonDeltaMm > 0.0f &&
			Report.PeakPelvisFoldBalloonDeltaMm > Config.MaxAllowedPelvisBalloonDeltaMm)
		{
			Report.FailureCodes.AddUnique(TEXT("EXTREME_POSE_PELVIS_COLLIDER_BALLOON"));
		}
		if (Config.MaxAllowedFloorSubmergenceMm > 0.0f &&
			Report.WorstFloorSubmergenceMm > Config.MaxAllowedFloorSubmergenceMm)
		{
			Report.FailureCodes.AddUnique(TEXT("GARMENT_FLOOR_POOL_TUNNELING"));
		}
		if (Config.MaxAllowedFloorHemSelfIntersectionCount > 0 &&
			Report.PeakFloorHemSelfIntersectionCount > Config.MaxAllowedFloorHemSelfIntersectionCount)
		{
			Report.FailureCodes.AddUnique(TEXT("EXTREME_POSE_FLOOR_HEM_SELF_INTERSECTION"));
		}
		if (Report.bReachedQuadrupedHandSupportPhase && (
			(Config.MaxAllowedQuadrupedHandFloorGapMm > 0.0f && Report.PeakQuadrupedHandFloorGapMm > Config.MaxAllowedQuadrupedHandFloorGapMm) ||
			(Config.MaxAllowedQuadrupedThumbBelowPalmMm > 0.0f && Report.PeakQuadrupedThumbBelowPalmMm > Config.MaxAllowedQuadrupedThumbBelowPalmMm)))
		{
			Report.FailureCodes.AddUnique(TEXT("EXTREME_POSE_FLOATING_HANDS_GAP"));
		}
		if (Report.PeakKneeOrShinPokeVertCount >= 4)
		{
			Report.FailureCodes.AddUnique(TEXT("EXTREME_POSE_KNEE_OR_SHIN_TUNNELING"));
		}
		if (Report.bReachedStandUpRecoveryPhase && (
			(Config.MaxAllowedStandUpSnapMm > 0.0f && Report.StandUpPeakHemSnapMm > Config.MaxAllowedStandUpSnapMm) ||
			(Config.MaxAllowedPostStandUpResidualRiseMm > 0.0f && Report.PostStandUpResidualHemRiseMm > Config.MaxAllowedPostStandUpResidualRiseMm)))
		{
			Report.FailureCodes.AddUnique(TEXT("GARMENT_STANDUP_HEM_SNAG_EXPLOSION"));
		}

		Report.bPassed = (Report.FailureCodes.Num() == 0);
		Report.FailureCode = Report.bPassed ? TEXT("NONE") : Report.FailureCodes[0];
		ExtremePoseInternal::PopulateReportJson(Report);
		return Report;
	}

	FExtremePoseOpticsReport RunExtremePoseClothAndFloorOptics(
		UObject* BodyMeshOrComponent,
		UObject* GarmentMeshOrComponent,
		UAnimSequenceBase* ExtremePoseAnimation,
		const FExtremePoseOpticsConfig& Config)
	{
		FExtremePoseOpticsReport Report;
		auto FailWith = [&](const TCHAR* Code, const FString& Msg) -> FExtremePoseOpticsReport
		{
			Report.bPassed = false;
			Report.FailureCode = Code;
			Report.FailureCodes.AddUnique(Code);
			Report.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — ExtremePose] FAIL (%s): %s"), Code, *Msg);
			ExtremePoseInternal::PopulateReportJson(Report);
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

		if (!IsValid(BodySkinned) || !IsValid(GarmentSkinned) || !IsValid(ExtremePoseAnimation) ||
			BodySkinned->IsTemplate() || GarmentSkinned->IsTemplate() || ExtremePoseAnimation->IsTemplate() ||
			!BodySkinned->IsRegistered() || !GarmentSkinned->IsRegistered())
		{
			return FailWith(TEXT("EXTREME_POSE_INVALID_INPUT"), TEXT("Body, Garment, and ExtremePoseAnimation must be live valid registered targets."));
		}
		if (ExtremePoseAnimation->IsA<UAnimMontage>() || ExtremePoseAnimation->IsValidAdditive() || ExtremePoseAnimation->GetPlayLength() <= 0.01f)
		{
			return FailWith(TEXT("EXTREME_POSE_INVALID_INPUT"), TEXT("ExtremePoseAnimation must be a non-additive UAnimSequenceBase with PlayLength > 0.01s."));
		}
		UWorld* LiveWorld = GarmentSkinned->GetWorld() ? GarmentSkinned->GetWorld() : BodySkinned->GetWorld();
		if (!IsValid(LiveWorld) || !IsValid(BodySkel) || !BodySkel->GetSkeletalMeshAsset())
		{
			return FailWith(TEXT("EXTREME_POSE_INVALID_INPUT"), TEXT("Components must belong to a valid UWorld with a valid Body USkeletalMesh."));
		}

		Report.BodyTargetName = BodySkinned->GetName();
		Report.GarmentTargetName = GarmentSkinned->GetName();
		Report.AnimationName = ExtremePoseAnimation->GetName();
		Report.AppliedGarmentStyle = Config.GarmentStyle.IsEmpty() ? TEXT("tunic") : Config.GarmentStyle.ToLower();

		ExtremePoseInternal::FPoseBoneSet Bones;
		ExtremePoseInternal::ResolvePoseBones(BodySkel->GetSkeletalMeshAsset()->GetRefSkeleton(), Bones);

		TArray<USkeletalMeshComponent*> IntermediateAnimComps;
		USkeletalMeshComponent* AnimDriver = ResolveExternalAnimationDriverComponent(BodySkel, Config.OptionalAnimationDriverComponent, &IntermediateAnimComps);
		const bool bHasExternalDriver = (IsValid(AnimDriver) && AnimDriver != BodySkel);
		const bool bGarmentIsSeparateSkel = (IsValid(GarmentSkel) && GarmentSkel != BodySkel);
		const bool bScrubGarmentDirect = bGarmentIsSeparateSkel && GarmentSkel != AnimDriver && !GarmentSkel->LeaderPoseComponent.IsValid() &&
			!(GarmentSkel->GetAnimationMode() == EAnimationMode::AnimationBlueprint && GarmentSkel->GetAnimInstance() != nullptr);
		const bool bTickGarmentAnimBp = bGarmentIsSeparateSkel && !bScrubGarmentDirect && GarmentSkel != AnimDriver && !GarmentSkel->LeaderPoseComponent.IsValid();

		struct FAnimSnap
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
		auto SaveSnap = [](USkeletalMeshComponent* C) -> FAnimSnap
		{
			FAnimSnap S;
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
		const FAnimSnap PrevDriverSnap = SaveSnap(AnimDriver);
		const FAnimSnap PrevGarmSnap = bScrubGarmentDirect ? SaveSnap(GarmentSkel) : FAnimSnap();

		FSkeletalAuditGuardOptions DriverOpts;
		DriverOpts.bEnableEditorAnimation = true;
		DriverOpts.bForceEnableAnimation = true;
		FScopedSkeletalAuditGuard DriverGuard;
		if (bHasExternalDriver && AnimDriver != GarmentSkel) DriverGuard.Attach(AnimDriver, DriverOpts);

		TArray<TWeakObjectPtr<USkeletalMeshComponent>> WeakInterms;
		TArray<FScopedSkeletalAuditGuard> IntermGuards;
		for (USkeletalMeshComponent* IC : IntermediateAnimComps)
		{
			if (IsValid(IC) && IC != AnimDriver && IC != BodySkel && IC != GarmentSkel)
			{
				WeakInterms.Add(IC);
				IntermGuards.Emplace(IC, DriverOpts);
			}
		}

		FSkeletalAuditGuardOptions BodyOpts;
		BodyOpts.bEnableEditorAnimation = true;
		BodyOpts.bEnableEditorCloth = (BodySkel == GarmentSkel);
		BodyOpts.bForceEnableAnimation = true;
		BodyOpts.bCreateTempClothActorsIfNeeded = (BodySkel == GarmentSkel);
		BodyOpts.bRecreateClothOnRestore = Config.bRestoreStateOnExit && (BodySkel == GarmentSkel);
		FScopedSkeletalAuditGuard BodyGuard(BodySkel, BodyOpts);

		FSkeletalAuditGuardOptions GarmOpts;
		GarmOpts.bEnableEditorAnimation = true;
		GarmOpts.bEnableEditorCloth = true;
		GarmOpts.bForceEnableAnimation = bScrubGarmentDirect || bTickGarmentAnimBp || (bHasExternalDriver && GarmentSkel == AnimDriver);
		GarmOpts.bCreateTempClothActorsIfNeeded = true;
		GarmOpts.bRecreateClothOnRestore = Config.bRestoreStateOnExit;
		FScopedSkeletalAuditGuard GarmGuard;
		if (bGarmentIsSeparateSkel) GarmGuard.Attach(GarmentSkel, GarmOpts);

		FScopedCompanionFaceSync CompanionFaceSync(BodySkinned, AnimDriver, &IntermediateAnimComps, GarmentSkinned);

		FScopedIntCVarOverrides ScopedClothSync(/*bInFlushBeforeAndAfter=*/false);
		ScopedClothSync.OverrideInt(TEXT("p.ChaosCloth.UseTimeStepSmoothing"), 0);
		ScopedClothSync.OverrideInt(TEXT("p.ClothPhysics.WaitForParallelClothTask"), 0);

		// Honor Config.ActiveLOD cleanly per UE 5.9 SkinnedMeshComponent.cpp:112,4662-4833:
		// never mutate ForcedLodModel when global r.SkeletalMeshForceLOD >= 0 (GetForcedLOD returns GSkeletalMeshForceLOD+1!),
		// and always call UpdateLODStatus() on Body, Garment, and their LeaderPoseComponents so PredictedLODLevel syncs immediately!
		const IConsoleVariable* ForceLodCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.SkeletalMeshForceLOD"));
		const bool bGlobalForceLodActive = (ForceLodCVar != nullptr && ForceLodCVar->GetInt() >= 0);
		const int32 PrevBodyForcedLod = BodySkinned->GetForcedLOD();
		const int32 PrevGarmForcedLod = GarmentSkinned->GetForcedLOD();
		const bool bForceSpecificLod = (!bGlobalForceLodActive && Config.ActiveLOD >= 0);
		auto SyncAllLodStatuses = [](USkinnedMeshComponent* BComp, USkinnedMeshComponent* GComp)
		{
			if (IsValid(BComp))
			{
				if (USkinnedMeshComponent* BL = Cast<USkinnedMeshComponent>(BComp->LeaderPoseComponent.Get()); IsValid(BL))
				{
					BL->UpdateLODStatus();
				}
				BComp->UpdateLODStatus();
			}
			if (IsValid(GComp) && GComp != BComp)
			{
				if (USkinnedMeshComponent* GL = Cast<USkinnedMeshComponent>(GComp->LeaderPoseComponent.Get()); IsValid(GL) && GL != BComp)
				{
					GL->UpdateLODStatus();
				}
				GComp->UpdateLODStatus();
			}
		};
		if (bForceSpecificLod)
		{
			BodySkinned->SetForcedLOD(Config.ActiveLOD + 1);
			if (GarmentSkinned != BodySkinned)
			{
				GarmentSkinned->SetForcedLOD(Config.ActiveLOD + 1);
			}
		}
		SyncAllLodStatuses(BodySkinned, GarmentSkinned);

		// Precompute per-vertex Arm/Hand/Head, Foot/Toe, and Left/Right Palm+Thumb masks from render-order skin weights
		// so clasped prayer hands, bare feet extending past open kneeling hems, and quadruped palm grounding are exact!
		TBitArray<> BodyArmHeadVertMask, GarmArmHeadVertMask, BodyFootVertMask;
		TBitArray<> BodyPalmVertMaskL, BodyPalmVertMaskR, BodyThumbVertMaskL, BodyThumbVertMaskR;
		ExtremePoseInternal::BuildArmOrHeadVertexMask(BodySkinned->GetSkinnedAsset(), FMath::Max(0, Config.ActiveLOD), BodyArmHeadVertMask);
		ExtremePoseInternal::BuildArmOrHeadVertexMask(GarmentSkinned->GetSkinnedAsset(), FMath::Max(0, Config.ActiveLOD), GarmArmHeadVertMask);
		ExtremePoseInternal::BuildBonePredicateVertexMask(BodySkinned->GetSkinnedAsset(), FMath::Max(0, Config.ActiveLOD),
			[](const FString& Low) { return ExtremePoseInternal::IsFootOrToeBoneName(Low); }, BodyFootVertMask, 0.45f);
		ExtremePoseInternal::BuildBonePredicateVertexMask(BodySkinned->GetSkinnedAsset(), FMath::Max(0, Config.ActiveLOD),
			[](const FString& Low) { return ExtremePoseInternal::IsPalmOrFingerBoneName(Low, true); }, BodyPalmVertMaskL, 0.45f);
		ExtremePoseInternal::BuildBonePredicateVertexMask(BodySkinned->GetSkinnedAsset(), FMath::Max(0, Config.ActiveLOD),
			[](const FString& Low) { return ExtremePoseInternal::IsPalmOrFingerBoneName(Low, false); }, BodyPalmVertMaskR, 0.45f);
		ExtremePoseInternal::BuildBonePredicateVertexMask(BodySkinned->GetSkinnedAsset(), FMath::Max(0, Config.ActiveLOD),
			[](const FString& Low) { return ExtremePoseInternal::IsThumbBoneName(Low, true); }, BodyThumbVertMaskL, 0.45f);
		ExtremePoseInternal::BuildBonePredicateVertexMask(BodySkinned->GetSkinnedAsset(), FMath::Max(0, Config.ActiveLOD),
			[](const FString& Low) { return ExtremePoseInternal::IsThumbBoneName(Low, false); }, BodyThumbVertMaskR, 0.45f);

		TWeakObjectPtr<USkeletalMeshComponent> WeakDriver(AnimDriver);
		TWeakObjectPtr<USkeletalMeshComponent> WeakBodySkel(BodySkel);
		TWeakObjectPtr<USkinnedMeshComponent> WeakBodySkinned(BodySkinned);
		TWeakObjectPtr<USkeletalMeshComponent> WeakGarmSkel(GarmentSkel);
		TWeakObjectPtr<USkinnedMeshComponent> WeakGarmSkinned(GarmentSkinned);
		TWeakObjectPtr<UWorld> WeakWorld(LiveWorld);
		FScopedChaosClothSimInEditorGuard ChaosSimEditorGuard(GarmentSkinned);

		ON_SCOPE_EXIT
		{
			if (USkeletalMeshComponent* G = WeakGarmSkel.Get(); IsValid(G)) G->WaitForExistingParallelClothSimulation_GameThread();
			if (USkeletalMeshComponent* B = WeakBodySkel.Get(); IsValid(B)) B->WaitForExistingParallelClothSimulation_GameThread();
			if (bForceSpecificLod)
			{
				if (USkinnedMeshComponent* BS = WeakBodySkinned.Get(); IsValid(BS)) BS->SetForcedLOD(PrevBodyForcedLod);
				if (USkinnedMeshComponent* GS = WeakGarmSkinned.Get(); IsValid(GS) && GS != WeakBodySkinned.Get()) GS->SetForcedLOD(PrevGarmForcedLod);
			}
			SyncAllLodStatuses(WeakBodySkinned.Get(), WeakGarmSkinned.Get());
			auto RestoreSnap = [](USkeletalMeshComponent* C, const FAnimSnap& S)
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
				RestoreSnap(WeakDriver.Get(), PrevDriverSnap);
				for (const TWeakObjectPtr<USkeletalMeshComponent>& WeakIC : WeakInterms)
				{
					if (USkeletalMeshComponent* IC = WeakIC.Get(); IsValid(IC))
					{
						IC->TickAnimation(0.0f, false);
						if (USkeletalMeshComponent* IC2 = WeakIC.Get(); IsValid(IC2))
						{
							IC2->RefreshBoneTransforms(nullptr);
							FinalizeBoneTransformsAndRefreshFollowers(IC2, true);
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
							FinalizeBoneTransformsAndRefreshFollowers(B2, true);
						}
					}
				}
				if (bScrubGarmentDirect)
				{
					RestoreSnap(WeakGarmSkel.Get(), PrevGarmSnap);
				}
				else if (bTickGarmentAnimBp)
				{
					if (USkeletalMeshComponent* G = WeakGarmSkel.Get(); IsValid(G))
					{
						G->TickAnimation(0.0f, false);
						if (USkeletalMeshComponent* G2 = WeakGarmSkel.Get(); IsValid(G2))
						{
							G2->RefreshBoneTransforms(nullptr);
							FinalizeBoneTransformsAndRefreshFollowers(G2, true);
						}
					}
				}
				CompanionFaceSync.SyncPoseFromBody(/*bMarkRenderDirty=*/true);
				if (USkinnedMeshComponent* GReset = WeakGarmSkinned.Get(); IsValid(GReset))
				{
					ResetClothSimulationAfterPoseRestore(GReset);
				}
				if (USkinnedMeshComponent* BReset = WeakBodySkinned.Get(); IsValid(BReset) && BReset != WeakGarmSkinned.Get())
				{
					ResetClothSimulationAfterPoseRestore(BReset);
				}
			}
			if (UWorld* W = WeakWorld.Get(); IsValid(W)) W->SendAllEndOfFrameUpdates();
		};

		auto InitScrub = [&](USkeletalMeshComponent* C)
		{
			if (!IsValid(C)) return;
			C->SetAnimationMode(EAnimationMode::AnimationSingleNode);
			if (C->GetSingleNodeInstance() == nullptr) C->InitAnim(true);
			C->SetAnimation(ExtremePoseAnimation);
			C->Stop();
		};
		InitScrub(AnimDriver);
		if (bScrubGarmentDirect) InitScrub(GarmentSkel);

		const float ClipLen = FMath::Max(ExtremePoseAnimation->GetPlayLength(), 0.05f);
		const float SafeRateScale = GetSafeAnimRateScale(ExtremePoseAnimation);
		const float SafeHz = FMath::Clamp(Config.SubstepHz, 30.0f, 240.0f);
		const float SubDt = 1.0f / SafeHz;
		const int32 NumCheckpoints = FMath::Clamp(Config.CheckpointCount, 6, 32);
		const bool bHardwareRhi = (!GUsingNullRHI && GDynamicRHI != nullptr && FApp::CanEverRender());
		Report.bUsedHardwareRhi = bHardwareRhi;
		FCaptureSession Session(LiveWorld, 256, /*bInEnableHardwareRhi=*/bHardwareRhi);
		USkinnedMeshComponent* CompanionFace = FindCompanionFaceSkinnedComponent(BodySkinned);
		TWeakObjectPtr<USkinnedMeshComponent> WeakFace(CompanionFace);

		int32 TotalSubsteps = 0;
		auto StepSubstep = [&](float AnimT, float Dt)
		{
			++TotalSubsteps;
			if (bHasExternalDriver)
			{
				if (USkeletalMeshComponent* D = WeakDriver.Get(); IsValid(D) && D->IsRegistered())
				{
					D->SetPosition(AnimT, false);
					D->TickAnimation(Dt, false);
					if (!WeakDriver.IsValid()) return;
					D->RefreshBoneTransforms(nullptr);
					if (!WeakDriver.IsValid()) return;
					FinalizeBoneTransformsAndRefreshFollowers(D, /*bMarkRenderDirty=*/false);
				}
				for (const TWeakObjectPtr<USkeletalMeshComponent>& WeakIC : WeakInterms)
				{
					if (USkeletalMeshComponent* IC = WeakIC.Get(); IsValid(IC) && IC->IsRegistered())
					{
						IC->TickAnimation(Dt, false);
						if (!WeakIC.IsValid()) return;
						IC->RefreshBoneTransforms(nullptr);
						if (!WeakIC.IsValid()) return;
						FinalizeBoneTransformsAndRefreshFollowers(IC, /*bMarkRenderDirty=*/false);
					}
				}
			}
			if (USkeletalMeshComponent* B = WeakBodySkel.Get(); IsValid(B) && B->IsRegistered())
			{
				if (!bHasExternalDriver) B->SetPosition(AnimT, false);
				B->TickAnimation(Dt, false);
				if (!WeakBodySkel.IsValid()) return;
				B->RefreshBoneTransforms(nullptr);
				if (!WeakBodySkel.IsValid()) return;
				FinalizeBoneTransformsAndRefreshFollowers(B, /*bMarkRenderDirty=*/true);
				if (!WeakBodySkel.IsValid()) return;
				CompanionFaceSync.SyncPoseFromBody(/*bMarkRenderDirty=*/true);
				B = WeakBodySkel.Get();
				if (!IsValid(B)) return;
				TickActorNonSkeletalHelperComponents(B->GetOwner(), Dt);
				if (USkeletalMeshComponent* B2 = WeakBodySkel.Get(); IsValid(B2))
				{
					if (!B2->bDisableClothSimulation && B2->GetClothingSimulationInteractor() != nullptr)
					{
						B2->TickClothing(Dt, B2->ClothTickFunction);
						if (USkeletalMeshComponent* B3 = WeakBodySkel.Get(); IsValid(B3))
						{
							B3->WaitForExistingParallelClothSimulation_GameThread();
							if (WeakBodySkel.Get() == WeakGarmSkel.Get()) Report.bSteppedLiveClothSimulation = true;
							B3->MarkRenderDynamicDataDirty();
						}
					}
					else
					{
						B2->MarkRenderDynamicDataDirty();
					}
				}
			}
			if (USkeletalMeshComponent* G = WeakGarmSkel.Get(); IsValid(G) && G->IsRegistered() && G != WeakBodySkel.Get())
			{
				if (bScrubGarmentDirect || bTickGarmentAnimBp)
				{
					if (bScrubGarmentDirect) G->SetPosition(AnimT, false);
					G->TickAnimation(Dt, false);
					if (!WeakGarmSkel.IsValid()) return;
					G->RefreshBoneTransforms(nullptr);
					if (!WeakGarmSkel.IsValid()) return;
					FinalizeBoneTransformsAndRefreshFollowers(G, /*bMarkRenderDirty=*/true);
				}
				if (USkeletalMeshComponent* G2 = WeakGarmSkel.Get(); IsValid(G2))
				{
					if (!G2->bDisableClothSimulation && G2->GetClothingSimulationInteractor() != nullptr)
					{
						G2->TickClothing(Dt, G2->ClothTickFunction);
						if (USkeletalMeshComponent* G3 = WeakGarmSkel.Get(); IsValid(G3))
						{
							G3->WaitForExistingParallelClothSimulation_GameThread();
							Report.bSteppedLiveClothSimulation = true;
							G3->MarkRenderDynamicDataDirty();
						}
					}
					else
					{
						G2->MarkRenderDynamicDataDirty();
					}
				}
			}
			else if (USkinnedMeshComponent* GChaos = WeakGarmSkinned.Get(); IsValid(GChaos) && GChaos->IsRegistered() &&
				!WeakGarmSkel.IsValid() && IsChaosClothComponent(GChaos))
			{
				if (StepChaosClothComponentSync(GChaos, Dt) && WeakGarmSkinned.IsValid())
				{
					Report.bSteppedLiveClothSimulation = true;
				}
			}
		};

		// Clean pose-and-reset cloth to AnimT=0 BEFORE initial gravity settle warmup so sequential lens calls
		// (e.g. KneelPrayer right after AllFours) never bleed leftover cloth momentum/folding into cp=0!
		StepSubstep(0.0f, SubDt);
		if (USkinnedMeshComponent* GResetInit = WeakGarmSkinned.Get(); IsValid(GResetInit))
		{
			ResetClothSimulationAfterPoseRestore(GResetInit, SubDt);
		}
		if (USkinnedMeshComponent* BResetInit = WeakBodySkinned.Get(); IsValid(BResetInit) && BResetInit != WeakGarmSkinned.Get())
		{
			ResetClothSimulationAfterPoseRestore(BResetInit, SubDt);
		}

		// Gravity settle warmup at t = 0
		const int32 WarmSteps = FMath::Clamp(FMath::RoundToInt32(FMath::Max(Config.InitialSettleSec, 0.0f) * SafeHz), 1, 240);
		for (int32 w = 0; w < WarmSteps; ++w)
		{
			StepSubstep(0.0f, SubDt);
		}

		// Record checkpoints across [0 .. ClipLen]
		TArray<FExtremePoseCheckpointSample> Checkpoints;
		Checkpoints.Reserve(NumCheckpoints);
		TArray<FOpticsVertexOffender> AllOffenders;
		double FloorZ = 0.0;
		float BaselinePelvisH = 90.0f;
		float BaselineHemAboveFloor = 10.0f;
		float BaselineAnteriorChestStandoffCm = 2.0f;
		float BaselinePelvisFoldStandoffCm = 2.0f;
		float BaselinePosteriorPelvisStandoffCm = 2.0f;
		float BaselineRearHemToKneeDistCm = 0.0f;
		bool bHasRearSkirtExtensionAtPitch = false;
		TArray<int32> HemVertIndices;
		TArray<TPair<int32, int32>> HemBorderEdges;
		TBitArray<> HemThreeHopNeighborVerts;
		TArray<FVector> PrevSubstepHemPos;
		TBitArray<> PrevSubstepHemValid;
		FVector PrevSubstepPelvisW = FVector::ZeroVector;
		bool bHasPrevSubstepPelvis = false;
		FVector SidePlotFwdAxis = FVector::RightVector;
		TArray<FVector> SnapBody[3], SnapGarm[3];
		float BestPitchForSnap = -1.0f;
		float BestKneelForSnap = -1.0f;
		bool bCapturedStandUpSnap = false;

		auto GetBoneWorldSafe = [&](int32 BoneIdx, FVector& OutW) -> bool
		{
			if (BoneIdx == INDEX_NONE || !WeakBodySkel.IsValid()) return false;
			FTransform XF;
			if (TryGetValidBoneWorldTransform(WeakBodySkel.Get(), BoneIdx, XF, true))
			{
				OutW = XF.GetLocation();
				return true;
			}
			return false;
		};

		// Tracks fine-grained (~30 Hz) single-step hem vertex snap with TBitArray validity & full 3D pelvis shift subtraction!
		auto SampleFineHemSnap = [&](const FActualGpuMeshReadbackData& CurGarmGeo, const FVector& CurPelvisW, bool bGotCurPelvis, float& InOutIntervalMaxSnapMm)
		{
			if (HemVertIndices.Num() == 0) return;
			const int32 NHem = HemVertIndices.Num();
			TArray<FVector> CurPos;
			CurPos.SetNumZeroed(NHem);
			TBitArray<> CurValid(false, NHem);
			const double PelvisShift3DCm = (bGotCurPelvis && bHasPrevSubstepPelvis)
				? FVector::Distance(CurPelvisW, PrevSubstepPelvisW)
				: 0.0;
			for (int32 hi = 0; hi < NHem; ++hi)
			{
				const int32 gv = HemVertIndices[hi];
				if (!CurGarmGeo.WorldPositions.IsValidIndex(gv)) continue;
				if (CurGarmGeo.ValidSectionVertexMask.IsValidIndex(gv) && !CurGarmGeo.ValidSectionVertexMask[gv]) continue;
				const FVector& GP = CurGarmGeo.WorldPositions[gv];
				if (!FMath::IsFinite(GP.X) || !FMath::IsFinite(GP.Y) || !FMath::IsFinite(GP.Z)) continue;
				CurPos[hi] = GP;
				CurValid[hi] = true;
				if (PrevSubstepHemValid.IsValidIndex(hi) && PrevSubstepHemValid[hi])
				{
					const float SnapMm = FMath::Max(0.0f, static_cast<float>(FVector::Distance(GP, PrevSubstepHemPos[hi]) - PelvisShift3DCm) * 10.0f);
					InOutIntervalMaxSnapMm = FMath::Max(InOutIntervalMaxSnapMm, SnapMm);
				}
			}
			PrevSubstepHemPos = MoveTemp(CurPos);
			PrevSubstepHemValid = MoveTemp(CurValid);
			if (bGotCurPelvis)
			{
				PrevSubstepPelvisW = CurPelvisW;
				bHasPrevSubstepPelvis = true;
			}
		};

		const int32 SnapSampleStride = FMath::Max(1, FMath::RoundToInt32(SafeHz / 30.0f));
		for (int32 cp = 0; cp < NumCheckpoints; ++cp)
		{
			const float TargetT = (NumCheckpoints > 1)
				? (static_cast<float>(cp) / static_cast<float>(NumCheckpoints - 1)) * ClipLen
				: 0.0f;
			float IntervalMaxHemSnapMm = 0.0f;
			if (cp > 0)
			{
				const float PrevT = (static_cast<float>(cp - 1) / static_cast<float>(NumCheckpoints - 1)) * ClipLen;
				const float WallDelta = (TargetT - PrevT) / SafeRateScale;
				// Up to 24000 substeps/checkpoint (200s @ 120Hz) preserves BOTH StepDt <= 1/SafeHz and exact
				// Steps * StepDt == WallDelta across long clips and slow RateScale without dropping simulation time.
				const int32 Steps = FMath::Clamp(FMath::CeilToInt(FMath::Min(WallDelta * SafeHz, 24000.0f)), 1, 24000);
				const float StepDt = WallDelta / static_cast<float>(Steps);
				for (int32 s = 1; s <= Steps; ++s)
				{
					StepSubstep(FMath::Lerp(PrevT, TargetT, static_cast<float>(s) / static_cast<float>(Steps)), StepDt);
					// Sample intermediate substeps at ~30 Hz so single-frame cloth snags during stand-up are measured
					// at substep granularity rather than across coarse checkpoint gaps!
					if (s < Steps && (s % SnapSampleStride == 0) && HemVertIndices.Num() > 0 && WeakGarmSkinned.IsValid())
					{
						FActualGpuMeshReadbackData MidGarm;
						if (ExtractActualWorldGeometryForPrimitive(WeakGarmSkinned.Get(), MidGarm))
						{
							FVector MidPelvis = FVector::ZeroVector;
							const bool bMidP = GetBoneWorldSafe(Bones.Pelvis, MidPelvis);
							SampleFineHemSnap(MidGarm, MidPelvis, bMidP, IntervalMaxHemSnapMm);
						}
					}
				}
			}

			if (!WeakBodySkinned.IsValid() || !WeakGarmSkinned.IsValid()) break;
			if (UWorld* W = WeakWorld.Get(); IsValid(W))
			{
				if (W->IsGameWorld() && !W->IsPaused())
				{
					++GFrameCounter;
					if (W->Scene) W->Scene->IncrementFrameNumber();
				}
				W->SendAllEndOfFrameUpdates();
			}

			FActualGpuMeshReadbackData BodyGeo, GarmGeo;
			bool bGotGeoms = false;
			if (Config.bUseGpuVramReadback && bHardwareRhi)
			{
				const FActualGpuMeshReadbackData* BPtr = nullptr;
				const FActualGpuMeshReadbackData* GPtr = nullptr;
				if (DispatchAndReadBodyBeforeGarmentGpuGeometry(Session, WeakBodySkinned.Get(), WeakGarmSkinned.Get(), WeakFace.Get(), BPtr, GPtr, nullptr, true) &&
					BPtr && GPtr && BPtr->WorldPositions.Num() > 0 && GPtr->WorldPositions.Num() > 0)
				{
					BodyGeo = *BPtr;
					GarmGeo = *GPtr;
					bGotGeoms = true;
					if (GPtr->bReadFromGpuVram) Report.bUsedGpuVramCheckpoints = true;
				}
			}
			if (!bGotGeoms)
			{
				bGotGeoms = ExtractActualWorldGeometryForPrimitive(WeakBodySkinned.Get(), BodyGeo) &&
					ExtractActualWorldGeometryForPrimitive(WeakGarmSkinned.Get(), GarmGeo) &&
					BodyGeo.WorldPositions.Num() > 0 && GarmGeo.WorldPositions.Num() > 0;
			}
			if (!bGotGeoms || !WeakBodySkel.IsValid()) continue;

			const bool bUseBodyBoneMask = (BodyGeo.bVerticesInRenderOrder && BodyArmHeadVertMask.Num() == BodyGeo.WorldPositions.Num());
			const bool bUseBodyFootMask = (BodyGeo.bVerticesInRenderOrder && BodyFootVertMask.Num() == BodyGeo.WorldPositions.Num());
			const bool bUseBodyHandMasks = (BodyGeo.bVerticesInRenderOrder &&
				BodyPalmVertMaskL.Num() == BodyGeo.WorldPositions.Num() && BodyPalmVertMaskR.Num() == BodyGeo.WorldPositions.Num());
			const bool bUseGarmBoneMask = (GarmGeo.bVerticesInRenderOrder && GarmArmHeadVertMask.Num() == GarmGeo.WorldPositions.Num());

			// Read live world bone locations for pose angle auto-detection
			FVector PelvisW = FVector::ZeroVector, SpineW = FVector::ZeroVector, NeckW = FVector::ZeroVector;
			FVector HipLW = FVector::ZeroVector, HipRW = FVector::ZeroVector;
			FVector KneeLW = FVector::ZeroVector, KneeRW = FVector::ZeroVector;
			FVector AnkleLW = FVector::ZeroVector, AnkleRW = FVector::ZeroVector;
			FVector HandLW = FVector::ZeroVector, HandRW = FVector::ZeroVector;
			const bool bGotPelvis = GetBoneWorldSafe(Bones.Pelvis, PelvisW);
			const bool bGotSpine = GetBoneWorldSafe(Bones.SpineMid, SpineW);
			const bool bGotNeck = GetBoneWorldSafe(Bones.Neck, NeckW);
			const bool bGotHipL = GetBoneWorldSafe(Bones.ThighL, HipLW);
			const bool bGotHipR = GetBoneWorldSafe(Bones.ThighR, HipRW);
			const bool bGotKneeL = GetBoneWorldSafe(Bones.CalfL, KneeLW);
			const bool bGotKneeR = GetBoneWorldSafe(Bones.CalfR, KneeRW);
			const bool bGotAnkleL = GetBoneWorldSafe(Bones.FootL, AnkleLW);
			const bool bGotAnkleR = GetBoneWorldSafe(Bones.FootR, AnkleRW);
			const bool bGotHandL = GetBoneWorldSafe(Bones.HandL, HandLW);
			const bool bGotHandR = GetBoneWorldSafe(Bones.HandR, HandRW);

			const FIntrinsicCharacterFrame CurFrame = DeriveIntrinsicCharacterFrame(WeakBodySkinned.Get(), true);
			if (cp == 0)
			{
				SidePlotFwdAxis = CurFrame.FwdAxis;
				// Detect FloorZ from lowest body vertex (sole of feet) + optional offset
				double MinBodyZ = DBL_MAX;
				for (int32 bv = 0; bv < BodyGeo.WorldPositions.Num(); ++bv)
				{
					if (BodyGeo.ValidSectionVertexMask.IsValidIndex(bv) && !BodyGeo.ValidSectionVertexMask[bv]) continue;
					if (!BodyGeo.WorldPositions[bv].ContainsNaN()) MinBodyZ = FMath::Min(MinBodyZ, BodyGeo.WorldPositions[bv].Z);
				}
				FloorZ = (MinBodyZ < DBL_MAX * 0.5 ? MinBodyZ : 0.0) + static_cast<double>(Config.FloorElevationOffsetCm);
				Report.DetectedFloorZCm = static_cast<float>(FloorZ);

				// Identify bottom hem ring vertices on rest/t=0 settled garment (lowest 5 cm band, excluding arm/sleeve cuffs)
				double MinGZ = DBL_MAX;
				for (int32 gv = 0; gv < GarmGeo.WorldPositions.Num(); ++gv)
				{
					if (GarmGeo.ValidSectionVertexMask.IsValidIndex(gv) && !GarmGeo.ValidSectionVertexMask[gv]) continue;
					if (bUseGarmBoneMask && GarmArmHeadVertMask[gv]) continue;
					if (!GarmGeo.WorldPositions[gv].ContainsNaN()) MinGZ = FMath::Min(MinGZ, GarmGeo.WorldPositions[gv].Z);
				}
				if (MinGZ < DBL_MAX * 0.5)
				{
					for (int32 gv = 0; gv < GarmGeo.WorldPositions.Num(); ++gv)
					{
						if (GarmGeo.ValidSectionVertexMask.IsValidIndex(gv) && !GarmGeo.ValidSectionVertexMask[gv]) continue;
						if (bUseGarmBoneMask && GarmArmHeadVertMask[gv]) continue;
						if (!GarmGeo.WorldPositions[gv].ContainsNaN() && GarmGeo.WorldPositions[gv].Z <= MinGZ + 5.0)
						{
							HemVertIndices.Add(gv);
						}
					}
				}
				// Precompute open bottom-hem border edges & 3-hop welded topological neighborhood around HemVertIndices
				// so floor-pooled cloth-on-cloth self-intersection strictly tests non-adjacent pooled upper skirt triangles!
				if (HemVertIndices.Num() >= 6 && GarmGeo.Indices.Num() >= 3)
				{
					const int32 NumG = GarmGeo.WorldPositions.Num();
					TArray<int32> GToW;
					TArray<FVector> WPts;
					TBitArray<> ValidMaskBits(true, NumG);
					if (GarmGeo.ValidSectionVertexMask.Num() == NumG)
					{
						for (int32 gv = 0; gv < NumG; ++gv)
						{
							ValidMaskBits[gv] = GarmGeo.ValidSectionVertexMask[gv];
						}
					}
					BuildWeldedVertexClusters27(GarmGeo.WorldPositions, &ValidMaskBits, 0.05, GToW, WPts);
					const int32 NumW = WPts.Num();
					TBitArray<> IsHemVert(false, NumG);
					TBitArray<> IsHemWelded(false, NumW);
					for (int32 hv : HemVertIndices)
					{
						if (IsHemVert.IsValidIndex(hv)) IsHemVert[hv] = true;
						if (GToW.IsValidIndex(hv) && IsHemWelded.IsValidIndex(GToW[hv])) IsHemWelded[GToW[hv]] = true;
					}
					auto MakeEdgeK = [](int32 A, int32 B) -> uint64
					{
						return (static_cast<uint64>(static_cast<uint32>(FMath::Min(A, B))) << 32) | static_cast<uint32>(FMath::Max(A, B));
					};
					TMap<uint64, int32> WEdgeCnt;
					TMap<uint64, TPair<int32, int32>> WEdgeOrig;
					TArray<TArray<int32, TInlineAllocator<6>>> WAdj;
					WAdj.SetNum(NumW);
					for (int32 t = 0; t + 2 < GarmGeo.Indices.Num(); t += 3)
					{
						const int32 I0 = static_cast<int32>(GarmGeo.Indices[t]);
						const int32 I1 = static_cast<int32>(GarmGeo.Indices[t + 1]);
						const int32 I2 = static_cast<int32>(GarmGeo.Indices[t + 2]);
						if (!GToW.IsValidIndex(I0) || !GToW.IsValidIndex(I1) || !GToW.IsValidIndex(I2)) continue;
						const int32 W0 = GToW[I0], W1 = GToW[I1], W2 = GToW[I2];
						if (W0 == INDEX_NONE || W1 == INDEX_NONE || W2 == INDEX_NONE || W0 == W1 || W1 == W2 || W2 == W0) continue;
						const int32 OrigTri[3] = { I0, I1, I2 };
						const int32 WeldTri[3] = { W0, W1, W2 };
						for (int32 e = 0; e < 3; ++e)
						{
							const int32 A = WeldTri[e], B = WeldTri[(e + 1) % 3];
							const uint64 EK = MakeEdgeK(A, B);
							++WEdgeCnt.FindOrAdd(EK);
							if (!WEdgeOrig.Contains(EK)) WEdgeOrig.Add(EK, TPair<int32, int32>(OrigTri[e], OrigTri[(e + 1) % 3]));
							WAdj[A].AddUnique(B);
							WAdj[B].AddUnique(A);
						}
					}
					for (const TPair<uint64, int32>& KV : WEdgeCnt)
					{
						if (KV.Value == 1)
						{
							const int32 WA = static_cast<int32>(KV.Key >> 32);
							const int32 WB = static_cast<int32>(KV.Key & 0xFFFFFFFFu);
							if (IsHemWelded.IsValidIndex(WA) && IsHemWelded[WA] && IsHemWelded.IsValidIndex(WB) && IsHemWelded[WB])
							{
								if (const TPair<int32, int32>* OP = WEdgeOrig.Find(KV.Key))
								{
									HemBorderEdges.Add(*OP);
								}
							}
						}
					}
					// BFS 3 topological hops from all hem welded verts so adjacent double-wall/trim strips never false-fire
					TBitArray<> NearHemW = IsHemWelded;
					TArray<int32> Frontier;
					for (int32 w = 0; w < NumW; ++w) if (NearHemW[w]) Frontier.Add(w);
					for (int32 hop = 0; hop < 3 && Frontier.Num() > 0; ++hop)
					{
						TArray<int32> NextF;
						for (int32 cur : Frontier)
						{
							for (int32 nb : WAdj[cur])
							{
								if (NearHemW.IsValidIndex(nb) && !NearHemW[nb])
								{
									NearHemW[nb] = true;
									NextF.Add(nb);
								}
							}
						}
						Frontier = MoveTemp(NextF);
					}
					HemThreeHopNeighborVerts.Init(false, NumG);
					for (int32 v = 0; v < NumG; ++v)
					{
						if (GToW.IsValidIndex(v) && NearHemW.IsValidIndex(GToW[v]) && NearHemW[GToW[v]])
						{
							HemThreeHopNeighborVerts[v] = true;
						}
					}
				}
				BaselinePelvisH = bGotPelvis ? static_cast<float>(PelvisW.Z - FloorZ) : 90.0f;
				Report.BaselinePelvisHeightCm = BaselinePelvisH;
			}

			// Update fine-grained hem snap tracker using consistent CPU geometry (matching intermediate substeps
			// so GPU-deformed VRAM checkpoints never mix against CPU substep reads and inject false snags!).
			if (GarmGeo.bReadFromGpuVram && WeakGarmSkinned.IsValid())
			{
				FActualGpuMeshReadbackData CpuSnapGarm;
				if (ExtractActualWorldGeometryForPrimitive(WeakGarmSkinned.Get(), CpuSnapGarm))
				{
					SampleFineHemSnap(CpuSnapGarm, PelvisW, bGotPelvis, IntervalMaxHemSnapMm);
				}
			}
			else
			{
				SampleFineHemSnap(GarmGeo, PelvisW, bGotPelvis, IntervalMaxHemSnapMm);
			}

			// Compute pose angles from live bones
			const FVector TorsoAxis = (bGotPelvis && bGotNeck)
				? (NeckW - PelvisW).GetSafeNormal()
				: ((bGotPelvis && bGotSpine) ? (SpineW - PelvisW).GetSafeNormal() : CurFrame.UpAxis);
			const float TorsoPitchDeg = ExtremePoseInternal::AngleDegBetween(TorsoAxis, FVector::UpVector);
			const FVector TorsoFwd = CurFrame.FwdAxis;
			const FVector TorsoLeft = CurFrame.LeftAxis;

			float MaxHipFlex = 0.0f;
			if (bGotHipL && bGotKneeL) MaxHipFlex = FMath::Max(MaxHipFlex, ExtremePoseInternal::AngleDegBetween(-TorsoAxis, (KneeLW - HipLW)));
			if (bGotHipR && bGotKneeR) MaxHipFlex = FMath::Max(MaxHipFlex, ExtremePoseInternal::AngleDegBetween(-TorsoAxis, (KneeRW - HipRW)));

			float MaxKneeFlex = 0.0f;
			if (bGotHipL && bGotKneeL && bGotAnkleL) MaxKneeFlex = FMath::Max(MaxKneeFlex, ExtremePoseInternal::AngleDegBetween(KneeLW - HipLW, AnkleLW - KneeLW));
			if (bGotHipR && bGotKneeR && bGotAnkleR) MaxKneeFlex = FMath::Max(MaxKneeFlex, ExtremePoseInternal::AngleDegBetween(KneeRW - HipRW, AnkleRW - KneeRW));

			FExtremePoseCheckpointSample Samp;
			Samp.TimeSec = TargetT;
			Samp.TorsoPitchFromUpDeg = TorsoPitchDeg;
			Samp.bTorsoFacingDown = (FVector::DotProduct(TorsoFwd, -FVector::UpVector) > 0.35);
			Samp.MaxHipFlexionDeg = MaxHipFlex;
			Samp.MaxKneeFlexionDeg = MaxKneeFlex;
			Samp.PelvisHeightAboveFloorCm = bGotPelvis ? static_cast<float>(PelvisW.Z - FloorZ) : BaselinePelvisH;

			// Compute hem height, floor submergence, floor pool spread, and stand-up transition snap
			TArray<float> HemZs;
			HemZs.Reserve(HemVertIndices.Num());
			FVector2D FloorPoolMin(DBL_MAX, DBL_MAX), FloorPoolMax(-DBL_MAX, -DBL_MAX);
			int32 FloorPoolCount = 0;
			for (int32 hi = 0; hi < HemVertIndices.Num(); ++hi)
			{
				const int32 gv = HemVertIndices[hi];
				if (!GarmGeo.WorldPositions.IsValidIndex(gv) || GarmGeo.WorldPositions[gv].ContainsNaN()) continue;
				const FVector& GP = GarmGeo.WorldPositions[gv];
				const float AboveFloorCm = static_cast<float>(GP.Z - FloorZ);
				HemZs.Add(AboveFloorCm);
				if (AboveFloorCm >= -0.5f && AboveFloorCm <= 4.5f)
				{
					FloorPoolMin.X = FMath::Min(FloorPoolMin.X, GP.X);
					FloorPoolMin.Y = FMath::Min(FloorPoolMin.Y, GP.Y);
					FloorPoolMax.X = FMath::Max(FloorPoolMax.X, GP.X);
					FloorPoolMax.Y = FMath::Max(FloorPoolMax.Y, GP.Y);
					++FloorPoolCount;
				}
			}
			if (HemZs.Num() > 0)
			{
				HemZs.Sort();
				const float HemP05Cm = ExtremePoseInternal::PercentileSorted(HemZs, 0.05f);
				double SumHem = 0.0;
				for (float Z : HemZs) SumHem += Z;
				Samp.HemMeanAboveFloorCm = static_cast<float>(SumHem / static_cast<double>(HemZs.Num()));
				if (cp == 0)
				{
					BaselineHemAboveFloor = Samp.HemMeanAboveFloorCm;
					Report.BaselineHemAboveFloorCm = BaselineHemAboveFloor;
				}
				if (HemP05Cm < 0.0f)
				{
					Samp.FloorSubmergenceMm = -HemP05Cm * 10.0f;
				}
			}
			if (FloorPoolCount >= 6)
			{
				Samp.FloorPoolSpreadCm = static_cast<float>(0.5 * FVector2D::Distance(FloorPoolMin, FloorPoolMax));
			}
			Samp.HemTransitionSnapMm = IntervalMaxHemSnapMm;

			// Anterior chest standoff & gravity-perpendicular bodice tenting drop (-WorldZ when torso pitched forward!)
			// Exclude arms/hands/head via bone mask so clasped prayer hands or hanging all-fours sleeves never corrupt!
			const FVector TorsoMidW = (bGotPelvis && bGotNeck) ? FMath::Lerp(PelvisW, NeckW, 0.58f) : CurFrame.Origin;
			{
				TArray<float> BodyAntFwds, GarmAntFwds;
				TArray<float> BodyPelvFwds, GarmPelvFwds;
				for (int32 bv = 0; bv < BodyGeo.WorldPositions.Num(); ++bv)
				{
					if (BodyGeo.ValidSectionVertexMask.IsValidIndex(bv) && !BodyGeo.ValidSectionVertexMask[bv]) continue;
					if (bUseBodyBoneMask && BodyArmHeadVertMask[bv]) continue;
					const FVector RelT = BodyGeo.WorldPositions[bv] - TorsoMidW;
					const double AlongT = FVector::DotProduct(RelT, TorsoAxis);
					const double LatAbs = FMath::Abs(FVector::DotProduct(RelT, TorsoLeft));
					const float Fwd = static_cast<float>(FVector::DotProduct(RelT, TorsoFwd));
					if (Fwd > 1.0f && LatAbs <= 13.0)
					{
						if (FMath::Abs(AlongT) <= 9.0) BodyAntFwds.Add(Fwd);
						if (bGotPelvis && FMath::Abs(FVector::DotProduct(BodyGeo.WorldPositions[bv] - PelvisW, TorsoAxis)) <= 6.0)
						{
							BodyPelvFwds.Add(Fwd);
						}
					}
				}
				for (int32 gv = 0; gv < GarmGeo.WorldPositions.Num(); ++gv)
				{
					if (GarmGeo.ValidSectionVertexMask.IsValidIndex(gv) && !GarmGeo.ValidSectionVertexMask[gv]) continue;
					if (bUseGarmBoneMask && GarmArmHeadVertMask[gv]) continue;
					const FVector RelT = GarmGeo.WorldPositions[gv] - TorsoMidW;
					const double AlongT = FVector::DotProduct(RelT, TorsoAxis);
					const double LatAbs = FMath::Abs(FVector::DotProduct(RelT, TorsoLeft));
					const float Fwd = static_cast<float>(FVector::DotProduct(RelT, TorsoFwd));
					if (Fwd > 1.0f && LatAbs <= 14.0)
					{
						if (FMath::Abs(AlongT) <= 9.0) GarmAntFwds.Add(Fwd);
						if (bGotPelvis && FMath::Abs(FVector::DotProduct(GarmGeo.WorldPositions[gv] - PelvisW, TorsoAxis)) <= 6.0)
						{
							GarmPelvFwds.Add(Fwd);
						}
					}
				}
				if (BodyAntFwds.Num() >= 4 && GarmAntFwds.Num() >= 4)
				{
					BodyAntFwds.Sort();
					GarmAntFwds.Sort();
					const float CurStandCm = ExtremePoseInternal::PercentileSorted(GarmAntFwds, 0.90f) - ExtremePoseInternal::PercentileSorted(BodyAntFwds, 0.90f);
					if (cp == 0)
					{
						BaselineAnteriorChestStandoffCm = CurStandCm;
					}
					else if (TorsoPitchDeg >= 30.0f && Samp.bTorsoFacingDown)
					{
						Samp.BodiceGravityTentDropMm = FMath::Max(0.0f, (CurStandCm - BaselineAnteriorChestStandoffCm) * 10.0f);
					}
				}
				if (BodyPelvFwds.Num() >= 4 && GarmPelvFwds.Num() >= 4)
				{
					BodyPelvFwds.Sort();
					GarmPelvFwds.Sort();
					const float CurPelvStandCm = ExtremePoseInternal::PercentileSorted(GarmPelvFwds, 0.85f) - ExtremePoseInternal::PercentileSorted(BodyPelvFwds, 0.85f);
					if (cp == 0)
					{
						BaselinePelvisFoldStandoffCm = CurPelvStandCm;
					}
					else
					{
						const float DeltaMm = FMath::Max(0.0f, (CurPelvStandCm - BaselinePelvisFoldStandoffCm) * 10.0f);
						const bool bIsGravityAlignedLoose = !Report.AppliedGarmentStyle.Equals(TEXT("fitted"), ESearchCase::IgnoreCase) &&
							Samp.bTorsoFacingDown && (TorsoPitchDeg >= Config.MinTorsoPitchForGravityTentDeg);
						if (bIsGravityAlignedLoose)
						{
							Samp.PelvisGravityDrapeDropMm = DeltaMm;
						}
						else
						{
							Samp.PelvisFoldBalloonDeltaMm = DeltaMm;
						}
					}
				}
			}

			// Upright baseline & active horizontal rear-glute/hip shelf overhang ("phantom second butt" jut on all-fours)
			// Measured strictly in the upper glute/hip band above the floor pool along HorizBackDir.
			if (bGotPelvis)
			{
				const double BandMinZ = FMath::Max(PelvisW.Z - 18.0, FloorZ + 10.0);
				const double BandMaxZ = PelvisW.Z + 12.0;
				const FVector NegTorsoXY(-TorsoAxis.X, -TorsoAxis.Y, 0.0);
				const FVector HorizBackDir = (cp > 0 && Samp.bTorsoFacingDown && NegTorsoXY.Size() >= 0.25)
					? NegTorsoXY.GetSafeNormal()
					: FVector(-TorsoFwd.X, -TorsoFwd.Y, 0.0).GetSafeNormal();
				if (!HorizBackDir.IsNearlyZero() && BandMaxZ > BandMinZ + 2.0)
				{
					TArray<float> BodyBacks, GarmBacks;
					FVector WorstShelfPtW = PelvisW;
					double BestShelfBack = -DBL_MAX;
					for (int32 bv = 0; bv < BodyGeo.WorldPositions.Num(); ++bv)
					{
						if (BodyGeo.ValidSectionVertexMask.IsValidIndex(bv) && !BodyGeo.ValidSectionVertexMask[bv]) continue;
						if (bUseBodyBoneMask && BodyArmHeadVertMask[bv]) continue;
						const FVector& BP = BodyGeo.WorldPositions[bv];
						if (BP.ContainsNaN() || BP.Z < BandMinZ || BP.Z > BandMaxZ) continue;
						const FVector RelP = BP - PelvisW;
						if (FMath::Abs(FVector::DotProduct(RelP, TorsoLeft)) > 18.0) continue;
						const float BackCm = static_cast<float>(FVector::DotProduct(RelP, HorizBackDir));
						if (BackCm > 0.0f) BodyBacks.Add(BackCm);
					}
					for (int32 gv = 0; gv < GarmGeo.WorldPositions.Num(); ++gv)
					{
						if (GarmGeo.ValidSectionVertexMask.IsValidIndex(gv) && !GarmGeo.ValidSectionVertexMask[gv]) continue;
						if (bUseGarmBoneMask && GarmArmHeadVertMask[gv]) continue;
						const FVector& GP = GarmGeo.WorldPositions[gv];
						if (GP.ContainsNaN() || GP.Z < BandMinZ || GP.Z > BandMaxZ) continue;
						const FVector RelP = GP - PelvisW;
						if (FMath::Abs(FVector::DotProduct(RelP, TorsoLeft)) > 18.0) continue;
						const float BackCm = static_cast<float>(FVector::DotProduct(RelP, HorizBackDir));
						if (BackCm > 0.0f)
						{
							GarmBacks.Add(BackCm);
							if (static_cast<double>(BackCm) > BestShelfBack)
							{
								BestShelfBack = static_cast<double>(BackCm);
								WorstShelfPtW = GP;
							}
						}
					}
					if (BodyBacks.Num() >= 4 && GarmBacks.Num() >= 4)
					{
						BodyBacks.Sort();
						GarmBacks.Sort();
						const float CurRearStandCm = ExtremePoseInternal::PercentileSorted(GarmBacks, 0.90f) -
							ExtremePoseInternal::PercentileSorted(BodyBacks, 0.90f);
						if (cp == 0)
						{
							BaselinePosteriorPelvisStandoffCm = CurRearStandCm;
						}
						else if ((TorsoPitchDeg >= 45.0f && Samp.bTorsoFacingDown) || MaxHipFlex >= 70.0f)
						{
							const float ShelfMm = FMath::Max(0.0f, (CurRearStandCm - FMath::Max(BaselinePosteriorPelvisStandoffCm, 0.0f)) * 10.0f);
							Samp.PosteriorPelvisShelfOverhangMm = ShelfMm;
							if (Config.MaxAllowedPosteriorPelvisShelfMm > 0.0f && ShelfMm > Config.MaxAllowedPosteriorPelvisShelfMm)
							{
								FOpticsVertexOffender Off;
								Off.FrameIndex = cp;
								Off.IssueType = TEXT("REAR_PELVIS_SHELF_OVERHANG");
								Off.RegionName = TEXT("PosteriorPelvisShelf");
								Off.LocationCm = WorstShelfPtW;
								Off.SeverityMm = ShelfMm;
								Off.SecondaryMetricMm = CurRearStandCm * 10.0f;
								Off.Detail = FString::Printf(
									TEXT("cp=%d(t=%.2fs) RearPelvisShelfDelta=%.1fmm(Abs=%.1fmm) World=(%.1f,%.1f,%.1f)"),
									cp, TargetT, ShelfMm, CurRearStandCm * 10.0f, WorstShelfPtW.X, WorstShelfPtW.Y, WorstShelfPtW.Z);
								PushBoundedOpticsOffender(AllOffenders, MoveTemp(Off), 32);
							}
						}
					}
				}
			}

			// 90-deg hip flexion rear-skirt board-hover & informational rear exposure rise (only on forward bow /
			// high hip flexion — never mis-classifies front hem as "rear hem" during a backward arch!).
			if (bGotPelvis && ((TorsoPitchDeg >= 40.0f && Samp.bTorsoFacingDown) || MaxHipFlex >= 65.0f) && HemVertIndices.Num() >= 6)
			{
				const FVector NegTorsoXY(-TorsoAxis.X, -TorsoAxis.Y, 0.0);
				const FVector HorizBackDir = (Samp.bTorsoFacingDown && NegTorsoXY.Size() >= 0.25)
					? NegTorsoXY.GetSafeNormal()
					: FVector(-TorsoFwd.X, -TorsoFwd.Y, 0.0).GetSafeNormal();
				if (!HorizBackDir.IsNearlyZero())
				{
					FVector RearHemSum = FVector::ZeroVector;
					int32 RearHemCnt = 0;
					for (int32 gv : HemVertIndices)
					{
						if (!GarmGeo.WorldPositions.IsValidIndex(gv) || GarmGeo.WorldPositions[gv].ContainsNaN()) continue;
						const FVector& GP = GarmGeo.WorldPositions[gv];
						const FVector RelP = GP - PelvisW;
						if (FVector::DotProduct(RelP, HorizBackDir) > 4.0 && FMath::Abs(FVector::DotProduct(RelP, TorsoLeft)) <= 18.0)
						{
							RearHemSum += GP;
							++RearHemCnt;
						}
					}
					if (RearHemCnt >= 3)
					{
						const FVector RearHemMean = RearHemSum / static_cast<double>(RearHemCnt);
						const FVector HipToRearHem = RearHemMean - PelvisW;
						const double BackHorizCm = FVector::DotProduct(HipToRearHem, HorizBackDir);
						const double DownDropCm = PelvisW.Z - RearHemMean.Z;
						if (BackHorizCm >= 8.0)
						{
							bHasRearSkirtExtensionAtPitch = true;
							Samp.RearHemGravityDropDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Atan2(DownDropCm, BackHorizCm)));
						}
						if (bGotKneeL && bGotKneeR)
						{
							const FVector MidKnee = 0.5 * (KneeLW + KneeRW);
							const float CurDist = static_cast<float>(FVector::Distance(RearHemMean, MidKnee));
							if (BaselineRearHemToKneeDistCm <= 0.1f) BaselineRearHemToKneeDistCm = CurDist;
							Samp.RearSkirtExposureRiseMm = FMath::Max(0.0f, (CurDist - BaselineRearHemToKneeDistCm) * 10.0f);
						}
					}
				}
			}

			// Seat/Thigh & Knee/Shin poke-through audit at active pose checkpoints (strictly excluding arms/hands/head;
			// bare feet ignore open bottom-hem border & floor-pooled skirt triangles while interior foot pokes still fail!)
			if (cp > 0 && (TorsoPitchDeg >= 30.0f || MaxHipFlex >= 55.0f || MaxKneeFlex >= 75.0f))
			{
				ExtremePoseInternal::FSimpleTriGrid GarmGrid;
				GarmGrid.Build(
					GarmGeo,
					PelvisW,
					3.5,
					(HemThreeHopNeighborVerts.Num() == GarmGeo.WorldPositions.Num()) ? &HemThreeHopNeighborVerts : nullptr,
					FloorZ + 6.0);
				const double PelvisToKneeMidZ = (bGotPelvis && bGotKneeL) ? 0.5 * (PelvisW.Z + KneeLW.Z) : (FloorZ + 55.0);
				for (int32 bv = 0; bv < BodyGeo.WorldPositions.Num(); ++bv)
				{
					if (BodyGeo.ValidSectionVertexMask.IsValidIndex(bv) && !BodyGeo.ValidSectionVertexMask[bv]) continue;
					if (bUseBodyBoneMask && BodyArmHeadVertMask[bv]) continue;
					const bool bIsFootVert = bUseBodyFootMask && BodyFootVertMask[bv];
					if (!BodyGeo.WorldNormals.IsValidIndex(bv)) continue;
					const FVector& BP = BodyGeo.WorldPositions[bv];
					const FVector BN = BodyGeo.WorldNormals[bv].GetSafeNormal();
					if (BP.ContainsNaN() || BN.IsNearlyZero()) continue;
					// Audit pelvis/glute/thigh/knee/shin range strictly above hem opening
					if (BP.Z < FloorZ + 4.0) continue;
					if (bGotPelvis && FVector::DistSquared(BP, PelvisW) > 95.0 * 95.0) continue;
					// Skip vertices directly on the open hem boundary (3.0 cm)
					bool bNearHem = false;
					for (int32 hi = 0; hi < HemVertIndices.Num(); hi += FMath::Max(1, HemVertIndices.Num() / 64))
					{
						const int32 hv = HemVertIndices[hi];
						if (GarmGeo.WorldPositions.IsValidIndex(hv) && FVector::DistSquared(BP, GarmGeo.WorldPositions[hv]) <= 3.0 * 3.0)
						{
							bNearHem = true;
							break;
						}
					}
					if (bNearHem) continue;

					float PenMm = 0.0f;
					if (GarmGrid.IsBodyPointPokingOutOfGarment(BP, BN, PenMm, /*bIgnoreHemOrFloorTris=*/bIsFootVert))
					{
						const bool bNearKneeBone = (bGotKneeL && FVector::DistSquared(BP, KneeLW) <= 22.0 * 22.0) ||
							(bGotKneeR && FVector::DistSquared(BP, KneeRW) <= 22.0 * 22.0);
						const double TorsoLenCm = (bGotPelvis && bGotNeck) ? FVector::Distance(PelvisW, NeckW) : 50.0;
						const double AlongTorsoCm = bGotPelvis ? FVector::DotProduct(BP - PelvisW, TorsoAxis) : 0.0;
						// Evaluate UpperTorsoOrAxilla BEFORE the PelvisToKneeMidZ fallback so low-bow / child's-pose
						// chest & axilla pokes below PelvisToKneeMidZ are never misclassified as KneeOrShin!
						const bool bIsUpperTorsoOrAxilla = !bNearKneeBone && bGotPelvis && bGotNeck && (AlongTorsoCm > TorsoLenCm * 0.38);
						const bool bIsKneeOrShin = bNearKneeBone || (!bIsUpperTorsoOrAxilla && (BP.Z < PelvisToKneeMidZ));

						if (bIsKneeOrShin) ++Samp.KneeOrShinPokeVertCount;
						else if (bIsUpperTorsoOrAxilla) ++Samp.UpperTorsoOrAxillaPokeVertCount;
						else ++Samp.SeatOrThighPokeVertCount;

						FOpticsVertexOffender Off;
						Off.VertexIndex = bv;
						Off.FrameIndex = cp;
						Off.IssueType = bIsKneeOrShin
							? TEXT("KNEE_SHIN_POKE")
							: (bIsUpperTorsoOrAxilla ? TEXT("UPPER_TORSO_AXILLA_POKE") : TEXT("SEAT_THIGH_POKE"));
						Off.RegionName = bIsKneeOrShin
							? TEXT("KneeOrShin")
							: (bIsUpperTorsoOrAxilla ? TEXT("UpperTorsoOrAxilla") : TEXT("SeatOrThigh"));
						Off.LocationCm = BP;
						Off.SeverityMm = PenMm;
						Off.Detail = FString::Printf(TEXT("cp=%d(t=%.2fs) %s v=%d Pen=%.1fmm World=(%.1f,%.1f,%.1f)"), cp, TargetT, *Off.IssueType, bv, PenMm, BP.X, BP.Y, BP.Z);
						PushBoundedOpticsOffender(AllOffenders, MoveTemp(Off), 32);
					}
				}
			}

			// Quadruped hand/palm-to-floor grounding gap & thumb kickstand audit (strictly during lowered-pelvis or
			// kneeling All-Fours holds where torso pitches >= 55 deg forward and hands are lowered below torso/chest
			// height — catches severe 10-25 cm and single-hand floating gaps while excluding standing deep bows & KneelPrayer!).
			if (cp > 0 && TorsoPitchDeg >= 55.0f && Samp.bTorsoFacingDown && bGotHandL && bGotHandR && bUseBodyHandMasks)
			{
				const bool bPelvisLoweredOrKneeling = (!bGotPelvis || BaselinePelvisH <= 10.0f ||
					Samp.PelvisHeightAboveFloorCm <= BaselinePelvisH * 0.75f || MaxKneeFlex >= 55.0f);
				const double TorsoRefZ = bGotPelvis ? FMath::Min(TorsoMidW.Z, PelvisW.Z) : TorsoMidW.Z;
				const double MaxLoweredHandZ = FMath::Max(FloorZ + 12.0, FMath::Min(FloorZ + 35.0, TorsoRefZ - 6.0));
				const bool bBothHandsLowered = (HandLW.Z < TorsoRefZ && HandRW.Z < TorsoRefZ &&
					HandLW.Z <= MaxLoweredHandZ && HandRW.Z <= MaxLoweredHandZ);
				if (bPelvisLoweredOrKneeling && bBothHandsLowered)
				{
					Samp.bQuadrupedHandsLowered = true;
					auto EvalOneHand = [&](const TBitArray<>& PalmMask, const TBitArray<>& ThumbMask, const TCHAR* SideTag)
					{
						double MinPalmZ = DBL_MAX;
						FVector LowPalmPt = FVector::ZeroVector;
						for (int32 bv = 0; bv < BodyGeo.WorldPositions.Num(); ++bv)
						{
							if (!PalmMask[bv]) continue;
							if (BodyGeo.ValidSectionVertexMask.IsValidIndex(bv) && !BodyGeo.ValidSectionVertexMask[bv]) continue;
							const FVector& P = BodyGeo.WorldPositions[bv];
							if (!P.ContainsNaN() && P.Z < MinPalmZ)
							{
								MinPalmZ = P.Z;
								LowPalmPt = P;
							}
						}
						double MinThumbZ = DBL_MAX;
						FVector LowThumbPt = FVector::ZeroVector;
						if (ThumbMask.Num() == BodyGeo.WorldPositions.Num())
						{
							for (int32 bv = 0; bv < BodyGeo.WorldPositions.Num(); ++bv)
							{
								if (!ThumbMask[bv]) continue;
								if (BodyGeo.ValidSectionVertexMask.IsValidIndex(bv) && !BodyGeo.ValidSectionVertexMask[bv]) continue;
								const FVector& P = BodyGeo.WorldPositions[bv];
								if (!P.ContainsNaN() && P.Z < MinThumbZ)
								{
									MinThumbZ = P.Z;
									LowThumbPt = P;
								}
							}
						}
						if (MinPalmZ < DBL_MAX * 0.5)
						{
							const float GapMm = FMath::Max(0.0f, static_cast<float>((MinPalmZ - FloorZ) * 10.0));
							Samp.QuadrupedHandFloorGapMm = FMath::Max(Samp.QuadrupedHandFloorGapMm, GapMm);
							if (Config.MaxAllowedQuadrupedHandFloorGapMm > 0.0f && GapMm > Config.MaxAllowedQuadrupedHandFloorGapMm)
							{
								FOpticsVertexOffender Off;
								Off.FrameIndex = cp;
								Off.IssueType = TEXT("FLOATING_HAND_GAP");
								Off.RegionName = FString::Printf(TEXT("QuadrupedHand_%s"), SideTag);
								Off.LocationCm = LowPalmPt;
								Off.SeverityMm = GapMm;
								Off.Detail = FString::Printf(TEXT("cp=%d(t=%.2fs) Hand_%s floating %.1fmm above FloorZ=%.1fcm World=(%.1f,%.1f,%.1f)"),
									cp, TargetT, SideTag, GapMm, FloorZ, LowPalmPt.X, LowPalmPt.Y, LowPalmPt.Z);
								PushBoundedOpticsOffender(AllOffenders, MoveTemp(Off), 32);
							}
							if (MinThumbZ < DBL_MAX * 0.5)
							{
								const float ThumbDropMm = FMath::Max(0.0f, static_cast<float>((MinPalmZ - MinThumbZ) * 10.0));
								Samp.QuadrupedThumbBelowPalmMm = FMath::Max(Samp.QuadrupedThumbBelowPalmMm, ThumbDropMm);
								if (Config.MaxAllowedQuadrupedThumbBelowPalmMm > 0.0f && ThumbDropMm > Config.MaxAllowedQuadrupedThumbBelowPalmMm)
								{
									FOpticsVertexOffender Off;
									Off.FrameIndex = cp;
									Off.IssueType = TEXT("THUMB_KICKSTAND_BELOW_PALM");
									Off.RegionName = FString::Printf(TEXT("QuadrupedThumb_%s"), SideTag);
									Off.LocationCm = LowThumbPt;
									Off.SeverityMm = ThumbDropMm;
									Off.Detail = FString::Printf(TEXT("cp=%d(t=%.2fs) Thumb_%s protrudes %.1fmm below palm plane World=(%.1f,%.1f,%.1f)"),
										cp, TargetT, SideTag, ThumbDropMm, LowThumbPt.X, LowThumbPt.Y, LowThumbPt.Z);
									PushBoundedOpticsOffender(AllOffenders, MoveTemp(Off), 32);
								}
							}
						}
					};
					// Both hands are verified inside the lowered quadruped support zone (<= MaxLoweredHandZ),
					// so both hands are audited cleanly (catches both dual-hand and single-hand floating gaps
					// up to 35 cm without false-flagging asymmetric reach/transition poses).
					EvalOneHand(BodyPalmVertMaskL, BodyThumbVertMaskL, TEXT("L"));
					EvalOneHand(BodyPalmVertMaskR, BodyThumbVertMaskR, TEXT("R"));
				}
			}

			// Floor-pooled cloth-on-cloth hem self-intersection audit: tests bottom-hem border segments against
			// non-adjacent (>= 3 topological hops away) pooled upper skirt triangles resting near the floor!
			if (cp > 0 && Samp.FloorPoolSpreadCm > 2.0f && HemBorderEdges.Num() >= 4 &&
				HemThreeHopNeighborVerts.Num() == GarmGeo.WorldPositions.Num())
			{
				struct FPoolTri { FVector P0, P1, P2, N; };
				TArray<FPoolTri> PoolTris;
				TMap<FIntVector, TArray<int32, TInlineAllocator<8>>> PoolCells;
				constexpr double PoolCellCm = 3.0;
				const double PoolMaxZ = FloorZ + 14.0;
				for (int32 t = 0; t + 2 < GarmGeo.Indices.Num(); t += 3)
				{
					const int32 I0 = static_cast<int32>(GarmGeo.Indices[t]);
					const int32 I1 = static_cast<int32>(GarmGeo.Indices[t + 1]);
					const int32 I2 = static_cast<int32>(GarmGeo.Indices[t + 2]);
					if (!GarmGeo.WorldPositions.IsValidIndex(I0) || !GarmGeo.WorldPositions.IsValidIndex(I1) || !GarmGeo.WorldPositions.IsValidIndex(I2)) continue;
					if (GarmGeo.ValidSectionVertexMask.IsValidIndex(I0) && !GarmGeo.ValidSectionVertexMask[I0]) continue;
					if (GarmGeo.ValidSectionVertexMask.IsValidIndex(I1) && !GarmGeo.ValidSectionVertexMask[I1]) continue;
					if (GarmGeo.ValidSectionVertexMask.IsValidIndex(I2) && !GarmGeo.ValidSectionVertexMask[I2]) continue;
					if (HemThreeHopNeighborVerts[I0] || HemThreeHopNeighborVerts[I1] || HemThreeHopNeighborVerts[I2]) continue;
					const FVector& P0 = GarmGeo.WorldPositions[I0];
					const FVector& P1 = GarmGeo.WorldPositions[I1];
					const FVector& P2 = GarmGeo.WorldPositions[I2];
					if (P0.ContainsNaN() || P1.ContainsNaN() || P2.ContainsNaN()) continue;
					if (FMath::Min3(P0.Z, P1.Z, P2.Z) > PoolMaxZ) continue;
					const FVector N = FVector::CrossProduct(P2 - P0, P1 - P0).GetSafeNormal();
					if (N.IsNearlyZero()) continue;
					const int32 TIdx = PoolTris.Add({ P0, P1, P2, N });
					const FBox TB = (FBox(ForceInit) + P0 + P1 + P2).ExpandBy(0.15);
					const FIntVector CMin(FMath::FloorToInt((TB.Min.X - PelvisW.X) / PoolCellCm), FMath::FloorToInt((TB.Min.Y - PelvisW.Y) / PoolCellCm), FMath::FloorToInt((TB.Min.Z - FloorZ) / PoolCellCm));
					const FIntVector CMax(FMath::FloorToInt((TB.Max.X - PelvisW.X) / PoolCellCm), FMath::FloorToInt((TB.Max.Y - PelvisW.Y) / PoolCellCm), FMath::FloorToInt((TB.Max.Z - FloorZ) / PoolCellCm));
					if ((CMax.X - CMin.X) > 16 || (CMax.Y - CMin.Y) > 16 || (CMax.Z - CMin.Z) > 16) continue;
					for (int32 cz = CMin.Z; cz <= CMax.Z; ++cz)
						for (int32 cy = CMin.Y; cy <= CMax.Y; ++cy)
							for (int32 cx = CMin.X; cx <= CMax.X; ++cx)
								PoolCells.FindOrAdd(FIntVector(cx, cy, cz)).Add(TIdx);
				}

				if (PoolTris.Num() > 0)
				{
					TSet<int32> TestedTris;
					for (const TPair<int32, int32>& HE : HemBorderEdges)
					{
						if (!GarmGeo.WorldPositions.IsValidIndex(HE.Key) || !GarmGeo.WorldPositions.IsValidIndex(HE.Value)) continue;
						const FVector& A = GarmGeo.WorldPositions[HE.Key];
						const FVector& B = GarmGeo.WorldPositions[HE.Value];
						if (A.ContainsNaN() || B.ContainsNaN()) continue;
						if (FMath::Min(A.Z, B.Z) > PoolMaxZ) continue;
						const FVector EdgeVec = B - A;
						const double EdgeLen = EdgeVec.Size();
						if (EdgeLen < 0.05 || EdgeLen > 12.0) continue;
						const FVector Dir = EdgeVec / EdgeLen;

						const FBox EB = (FBox(ForceInit) + A + B).ExpandBy(0.15);
						const FIntVector CMin(FMath::FloorToInt((EB.Min.X - PelvisW.X) / PoolCellCm), FMath::FloorToInt((EB.Min.Y - PelvisW.Y) / PoolCellCm), FMath::FloorToInt((EB.Min.Z - FloorZ) / PoolCellCm));
						const FIntVector CMax(FMath::FloorToInt((EB.Max.X - PelvisW.X) / PoolCellCm), FMath::FloorToInt((EB.Max.Y - PelvisW.Y) / PoolCellCm), FMath::FloorToInt((EB.Max.Z - FloorZ) / PoolCellCm));
						TestedTris.Reset();
						bool bEdgePierced = false;
						FVector HitPt = 0.5 * (A + B);
						for (int32 cz = CMin.Z; cz <= CMax.Z && !bEdgePierced; ++cz)
						{
							for (int32 cy = CMin.Y; cy <= CMax.Y && !bEdgePierced; ++cy)
							{
								for (int32 cx = CMin.X; cx <= CMax.X && !bEdgePierced; ++cx)
								{
									if (const auto* Bucket = PoolCells.Find(FIntVector(cx, cy, cz)))
									{
										for (int32 TIdx : *Bucket)
										{
											if (TestedTris.Contains(TIdx)) continue;
											TestedTris.Add(TIdx);
											const FPoolTri& Tri = PoolTris[TIdx];
											if (FMath::Abs(FVector::DotProduct(Dir, Tri.N)) < 0.28) continue;
											const FVector E1 = Tri.P1 - Tri.P0;
											const FVector E2 = Tri.P2 - Tri.P0;
											const FVector PVec = FVector::CrossProduct(Dir, E2);
											const double Det = FVector::DotProduct(E1, PVec);
											if (FMath::Abs(Det) < 1.0e-8) continue;
											const double InvDet = 1.0 / Det;
											const FVector TVec = A - Tri.P0;
											const double U = FVector::DotProduct(TVec, PVec) * InvDet;
											if (U < 0.05 || U > 0.95) continue;
											const FVector QVec = FVector::CrossProduct(TVec, E1);
											const double V = FVector::DotProduct(Dir, QVec) * InvDet;
											if (V < 0.05 || (U + V) > 0.95) continue;
											const double TParam = FVector::DotProduct(E2, QVec) * InvDet;
											if (TParam >= EdgeLen * 0.08 && TParam <= EdgeLen * 0.92)
											{
												bEdgePierced = true;
												HitPt = A + Dir * TParam;
												break;
											}
										}
									}
								}
							}
						}
						if (bEdgePierced)
						{
							++Samp.FloorHemSelfIntersectionCount;
							FOpticsVertexOffender Off;
							Off.VertexIndex = HE.Key;
							Off.FrameIndex = cp;
							Off.IssueType = TEXT("FLOOR_HEM_SELF_INTERSECTION");
							Off.RegionName = TEXT("FloorPoolHem");
							Off.LocationCm = HitPt;
							Off.SeverityMm = static_cast<float>(EdgeLen * 10.0);
							Off.Detail = FString::Printf(TEXT("cp=%d(t=%.2fs) HemEdge(%d-%d) pierced non-adjacent pooled skirt layer World=(%.1f,%.1f,%.1f)"),
								cp, TargetT, HE.Key, HE.Value, HitPt.X, HitPt.Y, HitPt.Z);
							PushBoundedOpticsOffender(AllOffenders, MoveTemp(Off), 32);
						}
					}
				}
			}

			// Capture representative snapshots for 4-panel strip
			if (TorsoPitchDeg > BestPitchForSnap)
			{
				BestPitchForSnap = TorsoPitchDeg;
				SnapBody[0] = BodyGeo.WorldPositions;
				SnapGarm[0] = GarmGeo.WorldPositions;
			}
			if (MaxKneeFlex > BestKneelForSnap || (BestKneelForSnap < 10.0f && cp == NumCheckpoints / 2))
			{
				BestKneelForSnap = MaxKneeFlex;
				SnapBody[1] = BodyGeo.WorldPositions;
				SnapGarm[1] = GarmGeo.WorldPositions;
			}
			if (cp == NumCheckpoints - 1 || (!bCapturedStandUpSnap && cp > NumCheckpoints / 2 && Samp.PelvisHeightAboveFloorCm >= BaselinePelvisH * 0.82f))
			{
				SnapBody[2] = BodyGeo.WorldPositions;
				SnapGarm[2] = GarmGeo.WorldPositions;
				bCapturedStandUpSnap = true;
			}

			Checkpoints.Add(Samp);
		}

		FExtremePoseOpticsReport FinalReport = EvaluateExtremePoseFromCheckpoints(
			Checkpoints,
			BaselinePelvisH,
			BaselineHemAboveFloor,
			bHasRearSkirtExtensionAtPitch,
			Config);
		FinalReport.bUsedHardwareRhi = Report.bUsedHardwareRhi;
		FinalReport.bSteppedLiveClothSimulation = Report.bSteppedLiveClothSimulation;
		FinalReport.bUsedGpuVramCheckpoints = Report.bUsedGpuVramCheckpoints;
		FinalReport.TotalSimulatedSubsteps = TotalSubsteps;
		FinalReport.DetectedFloorZCm = Report.DetectedFloorZCm;
		FinalReport.BodyTargetName = Report.BodyTargetName;
		FinalReport.GarmentTargetName = Report.GarmentTargetName;
		FinalReport.AnimationName = Report.AnimationName;

		FinalizeTopOpticsOffenders(AllOffenders, 16);
		FinalReport.TopOffenders = MoveTemp(AllOffenders);

		if (!Config.OptionalDiagnosticStripPngPath.IsEmpty() && SnapBody[0].Num() > 0)
		{
			if (ExtremePoseInternal::ComposeExtremePoseStripPng(
				Config.OptionalDiagnosticStripPngPath,
				Config.StripResolution,
				FinalReport,
				SnapBody,
				SnapGarm,
				SidePlotFwdAxis,
				FloorZ))
			{
				FinalReport.DiagnosticStripPngPath = FPaths::ConvertRelativePathToFull(Config.OptionalDiagnosticStripPngPath);
			}
		}

		FinalReport.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — ExtremePose] %s (%s) Body=%s Garment=%s Anim=%s Style=%s Checkpoints=%d RHI=%s LiveCloth=%d | PeakPitch=%.1fdeg Hip=%.1fdeg Knee=%.1fdeg | GravTent=%.1fmm RearDrop=%.1fdeg(InfoExp=%.1fmm) RearShelf=%.1fmm PelvBal=%.1fmm | FloorSub=%.1fmm(Pool=%.1fcm,HemSelfInt=%d) HandGap=%.1fmm(Thumb=%.1fmm) StandSnap=%.1fmm(ResRise=%.1fmm) | PokeSeat=%d UpperAxilla=%d Knee=%d"),
			FinalReport.bPassed ? TEXT("PASS") : TEXT("FAIL"),
			*FinalReport.FailureCode,
			*FinalReport.BodyTargetName,
			*FinalReport.GarmentTargetName,
			*FinalReport.AnimationName,
			*FinalReport.AppliedGarmentStyle,
			FinalReport.EvaluatedCheckpointCount,
			FinalReport.bUsedHardwareRhi ? TEXT("GPU") : TEXT("CPU"),
			FinalReport.bSteppedLiveClothSimulation ? 1 : 0,
			FinalReport.PeakTorsoPitchFromUpDeg,
			FinalReport.PeakHipFlexionDeg,
			FinalReport.PeakKneeFlexionDeg,
			FinalReport.PeakBodiceGravityTentDropMm,
			FinalReport.MinRearHemGravityDropDeg,
			FinalReport.PeakInformationalRearSkirtExposureMm,
			FinalReport.PeakPosteriorPelvisShelfMm,
			FinalReport.PeakPelvisFoldBalloonDeltaMm,
			FinalReport.WorstFloorSubmergenceMm,
			FinalReport.PeakFloorPoolSpreadCm,
			FinalReport.PeakFloorHemSelfIntersectionCount,
			FinalReport.PeakQuadrupedHandFloorGapMm,
			FinalReport.PeakQuadrupedThumbBelowPalmMm,
			FinalReport.StandUpPeakHemSnapMm,
			FinalReport.PostStandUpResidualHemRiseMm,
			FinalReport.PeakSeatOrThighPokeVertCount,
			FinalReport.PeakUpperTorsoOrAxillaPokeVertCount,
			FinalReport.PeakKneeOrShinPokeVertCount);
		ExtremePoseInternal::PopulateReportJson(FinalReport);
		return FinalReport;
	}
}

#endif // ADO_WITH_EXTREME_POSE_OPTICS

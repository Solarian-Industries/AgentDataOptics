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
#include "ClothLODData.h"
#include "ClothPhysicalMeshData.h"
#include "ClothTetherData.h"
#include "ClothingAsset.h"
#include "ClothingSystemRuntimeTypes.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "MeshAdapter.h"
#include "Misc/App.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "PointWeightMap.h"
#include "RHI.h"
#include "ReferenceSkeleton.h"
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "Rendering/SkinWeightVertexBuffer.h"
#include "RenderingThread.h"
#include "SceneInterface.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Spatial/FastWinding.h"
#include "Spatial/MeshAABBTree3.h"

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

		/**
		 * Live simulation points (world space) of every cloth asset on Garment, before any GPU pass, and which of them are free
		 * to move. @return an empty string, or why the points could not be read.
		 */
		static FString ReadRawClothPoints(USkeletalMeshComponent* Garment, TArray<FVector>& OutPoints, TBitArray<>& OutFree)
		{
			const USkeletalMesh* Mesh = IsValid(Garment) ? Garment->GetSkeletalMeshAsset() : nullptr;
			if (!Mesh) return TEXT("Raw cloth points can only be read from a skeletal mesh garment.");
			Garment->WaitForExistingParallelClothSimulation_GameThread();
			const TMap<int32, FClothSimulData>& SimData = Garment->GetCurrentClothingData_AnyThread();
			const TArray<UClothingAssetBase*>& Assets = Mesh->GetMeshClothingAssets();
			const FTransform GarmentToWorld = Garment->GetComponentTransform();
			for (int32 Index = 0; Index < Assets.Num(); ++Index)
			{
				const UClothingAssetCommon* Cloth = Cast<UClothingAssetCommon>(Assets[Index]);
				const FClothSimulData* Live = SimData.Find(Index);
				if (!Cloth || !Live || Live->Positions.Num() == 0) continue;
				auto Matches = [Live](const FClothLODDataCommon& L) { return L.PhysicalMeshData.Vertices.Num() == Live->Positions.Num(); };
				const FClothLODDataCommon* Lod = (Cloth->LodData.IsValidIndex(Live->LODIndex) && Matches(Cloth->LodData[Live->LODIndex]))
					? &Cloth->LodData[Live->LODIndex] : Cloth->LodData.FindByPredicate(Matches);
				if (!Lod) continue;
				const FPointWeightMap* MaxDistance = Lod->PhysicalMeshData.FindWeightMap(EWeightMapTargetCommon::MaxDistance);
				const bool bHasMaxDistance = MaxDistance && MaxDistance->Num() == Live->Positions.Num();
				for (int32 Point = 0; Point < Live->Positions.Num(); ++Point)
				{
					OutPoints.Add(GarmentToWorld.TransformPosition(Live->ComponentRelativeTransform.TransformPosition(FVector(Live->Positions[Point]))));
					OutFree.Add(!bHasMaxDistance || (*MaxDistance)[Point] >= FClothTetherData::KinematicDistanceThreshold);
				}
			}
			return OutPoints.Num() > 0 ? FString() : FString(TEXT("The garment's cloth is not simulating."));
		}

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
			Root->SetNumberField(TEXT("sustained_upward_surface_loft_mm"), Report.SustainedUpwardSurfaceLoftMm);
			Root->SetNumberField(TEXT("peak_upward_surface_loft_mm"), Report.PeakUpwardSurfaceLoftMm);
			Root->SetNumberField(TEXT("peak_upward_surface_loft_p90_mm"), Report.PeakUpwardSurfaceLoftP90Mm);
			Root->SetStringField(TEXT("worst_upward_loft_nearest_bone"), Report.WorstUpwardLoftNearestBone);
			Root->SetNumberField(TEXT("worst_upward_loft_checkpoint"), Report.WorstUpwardLoftCheckpoint);
			Root->SetBoolField(TEXT("raw_cloth_depth_evaluated"), Report.bRawClothDepthEvaluated);
			Root->SetStringField(TEXT("raw_cloth_depth_note"), Report.RawClothDepthNote);
			Root->SetNumberField(TEXT("sustained_raw_inside_pct"), Report.SustainedRawInsidePct);
			Root->SetNumberField(TEXT("peak_raw_inside_point_count"), Report.PeakRawInsidePointCount);
			Root->SetNumberField(TEXT("peak_raw_inside_depth_mm"), Report.PeakRawInsideDepthMm);
			Root->SetNumberField(TEXT("peak_rendered_inside_depth_mm"), Report.PeakRenderedInsideDepthMm);
			Root->SetStringField(TEXT("deepest_raw_nearest_bone"), Report.DeepestRawNearestBone);
			Root->SetNumberField(TEXT("deepest_raw_checkpoint"), Report.DeepestRawCheckpoint);
			AddPlayStepStatsToJson(*Root, Report.Play);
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

	namespace ExtremePoseInternal
	{
		/**
		 * Marks cloth that hangs from where it is pinned to the body: over the last 10 cm of the shortest way from the nearest
		 * pin, it falls at more than 45 degrees. Its weight is on the pins, so a gap below it, such as between a hem and a foot,
		 * is not loft. Cloth that runs level stays unmarked, however far it fell before. Leaves both arrays empty without pins.
		 */
		static void FindHangingCloth(const FActualGpuMeshReadbackData& Garment, const TArray<FVector>& Pins, TBitArray<>& OutHanging, TBitArray<>& OutPinned)
		{
			constexpr double PinReachCm = 1.5;   // drawn cloth lies this close to the simulation point that drives it
			constexpr double LocalWayCm = 10.0;
			constexpr double MinFall = 0.70710678;   // sine of 45 degrees
			const TArray<FVector>& P = Garment.WorldPositions;
			const int32 Num = P.Num();
			OutHanging.Reset();
			OutPinned.Reset();

			auto Cell = [](const FVector& V, double Size)
			{
				return FIntVector(FMath::FloorToInt32(V.X / Size), FMath::FloorToInt32(V.Y / Size), FMath::FloorToInt32(V.Z / Size));
			};
			TMultiMap<FIntVector, int32> PinCells;
			for (int32 Pin = 0; Pin < Pins.Num(); ++Pin)
			{
				if (!Pins[Pin].ContainsNaN()) PinCells.Add(Cell(Pins[Pin], PinReachCm), Pin);
			}
			if (PinCells.Num() == 0) return;

			// Join the vertices that UV seams split, so that the way over the cloth can cross a seam.
			TMap<FVector, int32> FirstAt;
			TArray<int32> Joined;
			Joined.Init(INDEX_NONE, Num);
			for (int32 V = 0; V < Num; ++V)
			{
				if (!P[V].ContainsNaN()) Joined[V] = FirstAt.FindOrAdd(P[V], V);
			}
			TArray<TArray<int32, TInlineAllocator<8>>> Next;
			Next.SetNum(Num);
			for (int32 T = 0; T + 2 < Garment.Indices.Num(); T += 3)
			{
				for (int32 Edge = 0; Edge < 3; ++Edge)
				{
					const int32 A = static_cast<int32>(Garment.Indices[T + Edge]);
					const int32 B = static_cast<int32>(Garment.Indices[T + (Edge + 1) % 3]);
					if (!P.IsValidIndex(A) || !P.IsValidIndex(B) || Joined[A] == INDEX_NONE || Joined[B] == INDEX_NONE || Joined[A] == Joined[B]) continue;
					Next[Joined[A]].AddUnique(Joined[B]);
					Next[Joined[B]].AddUnique(Joined[A]);
				}
			}

			struct FStep { double Way; int32 Vert; };
			auto Shorter = [](const FStep& A, const FStep& B) { return A.Way < B.Way; };
			TArray<double> Way;
			TArray<int32> Prev;
			TArray<FStep> Heap;
			Way.Init(DBL_MAX, Num);
			Prev.Init(INDEX_NONE, Num);
			for (int32 V = 0; V < Num; ++V)
			{
				if (Joined[V] != V) continue;
				const FIntVector Mid = Cell(P[V], PinReachCm);
				bool bPinned = false;
				for (int32 Near = 0; Near < 27 && !bPinned; ++Near)
				{
					const FIntVector Key = Mid + FIntVector(Near % 3 - 1, Near / 3 % 3 - 1, Near / 9 - 1);
					for (auto It = PinCells.CreateConstKeyIterator(Key); It && !bPinned; ++It)
					{
						bPinned = FVector::DistSquared(Pins[It.Value()], P[V]) <= PinReachCm * PinReachCm;
					}
				}
				if (!bPinned) continue;
				Way[V] = 0.0;
				Heap.HeapPush(FStep{ 0.0, V }, Shorter);
			}
			if (Heap.Num() == 0) return;
			while (Heap.Num() > 0)
			{
				FStep Step;
				Heap.HeapPop(Step, Shorter);
				if (Step.Way > Way[Step.Vert]) continue;
				for (const int32 To : Next[Step.Vert])
				{
					const double NewWay = Step.Way + FVector::Dist(P[Step.Vert], P[To]);
					if (NewWay >= Way[To]) continue;
					Way[To] = NewWay;
					Prev[To] = Step.Vert;
					Heap.HeapPush(FStep{ NewWay, To }, Shorter);
				}
			}

			OutHanging.Init(false, Num);
			OutPinned.Init(false, Num);
			for (int32 V = 0; V < Num; ++V)
			{
				const int32 J = Joined[V];
				if (J == INDEX_NONE || Way[J] == DBL_MAX) continue;
				if (Prev[J] == INDEX_NONE)
				{
					OutPinned[V] = true;
					continue;
				}
				int32 From = Prev[J];
				while (Prev[From] != INDEX_NONE && Way[J] - Way[From] < LocalWayCm) From = Prev[From];
				OutHanging[V] = P[From].Z - P[J].Z > MinFall * (Way[J] - Way[From]);
			}
		}
	}

	FUpwardSurfaceLoftResult EvaluateUpwardSurfaceGravityLoft(
		const FActualGpuMeshReadbackData& Body,
		const FActualGpuMeshReadbackData& Garment,
		const FExtremePoseOpticsConfig& Config,
		const TArray<FVector>* OptionalPinnedPoints)
	{
		constexpr double TopCellCm = 1.0;
		constexpr double ClothCellCm = 2.0;
		constexpr double MaxClothAboveCm = 12.0;     // farther cloth is a tent or another layer, not resting cloth
		constexpr double MaxClothBelowCm = 1.0;      // slightly sunk cloth still counts as resting (clearance 0)
		constexpr double MinClothUpDot = 0.35;       // near-vertical cloth hangs beside the skin, it does not rest on it
		constexpr double TopLayerToleranceCm = 1.5;
		constexpr int32 BridgeReachCells = 20;
		constexpr int32 MaxEvaluated = 6000;
		constexpr double PatchCellCm = 6.0;
		constexpr int32 MinPatchSamples = 8;

		FUpwardSurfaceLoftResult Out;
		const int32 NumB = Body.WorldPositions.Num();
		const int32 NumG = Garment.WorldPositions.Num();
		if (NumB == 0 || NumG == 0 || Body.WorldNormals.Num() != NumB) return Out;

		auto VertOk = [](const FActualGpuMeshReadbackData& M, int32 v) -> bool
		{
			return M.WorldPositions.IsValidIndex(v) && !M.WorldPositions[v].ContainsNaN() &&
				(!M.ValidSectionVertexMask.IsValidIndex(v) || M.ValidSectionVertexMask[v]);
		};
		// Height of triangle ABC above (X, Y), when the point is inside its XY footprint.
		auto HeightAt = [](const FVector& A, const FVector& B, const FVector& C, double X, double Y, double& OutZ) -> bool
		{
			const double Den = (B.Y - C.Y) * (A.X - C.X) + (C.X - B.X) * (A.Y - C.Y);
			if (FMath::Abs(Den) < 1.0e-10) return false;
			const double WA = ((B.Y - C.Y) * (X - C.X) + (C.X - B.X) * (Y - C.Y)) / Den;
			const double WB = ((C.Y - A.Y) * (X - C.X) + (A.X - C.X) * (Y - C.Y)) / Den;
			const double WC = 1.0 - WA - WB;
			if (WA < -1.0e-6 || WB < -1.0e-6 || WC < -1.0e-6) return false;
			OutZ = WA * A.Z + WB * B.Z + WC * C.Z;
			return true;
		};
		auto CellXY = [](double X, double Y, double CellCm) -> FIntPoint
		{
			return FIntPoint(FMath::FloorToInt32(X / CellCm), FMath::FloorToInt32(Y / CellCm));
		};

		// Topmost skin height per 1 cm column, so skin shadowed by another body part above it is skipped.
		TMap<FIntPoint, double> TopZ;
		auto RaiseTop = [&TopZ](const FIntPoint& Key, double Z)
		{
			double& Cur = TopZ.FindOrAdd(Key, -DBL_MAX);
			Cur = FMath::Max(Cur, Z);
		};
		for (int32 v = 0; v < NumB; ++v)
		{
			if (VertOk(Body, v)) RaiseTop(CellXY(Body.WorldPositions[v].X, Body.WorldPositions[v].Y, TopCellCm), Body.WorldPositions[v].Z);
		}
		for (int32 t = 0; t + 2 < Body.Indices.Num(); t += 3)
		{
			const int32 I0 = static_cast<int32>(Body.Indices[t]);
			const int32 I1 = static_cast<int32>(Body.Indices[t + 1]);
			const int32 I2 = static_cast<int32>(Body.Indices[t + 2]);
			if (!VertOk(Body, I0) || !VertOk(Body, I1) || !VertOk(Body, I2)) continue;
			const FVector& A = Body.WorldPositions[I0];
			const FVector& B = Body.WorldPositions[I1];
			const FVector& C = Body.WorldPositions[I2];
			const FIntPoint Lo = CellXY(FMath::Min3(A.X, B.X, C.X), FMath::Min3(A.Y, B.Y, C.Y), TopCellCm);
			const FIntPoint Hi = CellXY(FMath::Max3(A.X, B.X, C.X), FMath::Max3(A.Y, B.Y, C.Y), TopCellCm);
			if (Hi.X - Lo.X > 64 || Hi.Y - Lo.Y > 64) continue;
			for (int32 y = Lo.Y; y <= Hi.Y; ++y)
				for (int32 x = Lo.X; x <= Hi.X; ++x)
				{
					double Z = 0.0;
					if (HeightAt(A, B, C, (x + 0.5) * TopCellCm, (y + 0.5) * TopCellCm, Z)) RaiseTop(FIntPoint(x, y), Z);
				}
		}

		TBitArray<> Hanging;
		TBitArray<> Pinned;
		if (OptionalPinnedPoints) ExtremePoseInternal::FindHangingCloth(Garment, *OptionalPinnedPoints, Hanging, Pinned);
		// A triangle hangs when every corner that is free to move does.
		auto Hangs = [&](int32 T)
		{
			const int32 I0 = static_cast<int32>(Garment.Indices[T]);
			const int32 I1 = static_cast<int32>(Garment.Indices[T + 1]);
			const int32 I2 = static_cast<int32>(Garment.Indices[T + 2]);
			return Hanging.Num() > 0 && (Hanging[I0] || Hanging[I1] || Hanging[I2]) &&
				(Hanging[I0] || Pinned[I0]) && (Hanging[I1] || Pinned[I1]) && (Hanging[I2] || Pinned[I2]);
		};

		// Cloth triangles that lie flat enough to rest on something, bucketed by XY column.
		TMap<FIntPoint, TArray<int32>> ClothCells;
		for (int32 t = 0; t + 2 < Garment.Indices.Num(); t += 3)
		{
			const int32 I0 = static_cast<int32>(Garment.Indices[t]);
			const int32 I1 = static_cast<int32>(Garment.Indices[t + 1]);
			const int32 I2 = static_cast<int32>(Garment.Indices[t + 2]);
			if (!VertOk(Garment, I0) || !VertOk(Garment, I1) || !VertOk(Garment, I2)) continue;
			const FVector& A = Garment.WorldPositions[I0];
			const FVector& B = Garment.WorldPositions[I1];
			const FVector& C = Garment.WorldPositions[I2];
			const FVector N = FVector::CrossProduct(B - A, C - A).GetSafeNormal();
			if (FMath::Abs(N.Z) < MinClothUpDot) continue;
			const FIntPoint Lo = CellXY(FMath::Min3(A.X, B.X, C.X), FMath::Min3(A.Y, B.Y, C.Y), ClothCellCm);
			const FIntPoint Hi = CellXY(FMath::Max3(A.X, B.X, C.X), FMath::Max3(A.Y, B.Y, C.Y), ClothCellCm);
			if (Hi.X - Lo.X > 64 || Hi.Y - Lo.Y > 64) continue;
			for (int32 y = Lo.Y; y <= Hi.Y; ++y)
				for (int32 x = Lo.X; x <= Hi.X; ++x)
					ClothCells.FindOrAdd(FIntPoint(x, y)).Add(t);
		}

		// Covered, topmost, upward-facing skin.
		struct FSample { int32 Vert = 0; FVector P = FVector::ZeroVector; FVector N = FVector::UpVector; double GapCm = 0.0; bool bHangs = false; };
		TArray<FSample> Samples;
		TMap<FIntPoint, int32> SupportAt;
		for (int32 v = 0; v < NumB; ++v)
		{
			if (!VertOk(Body, v)) continue;
			const FVector N = Body.WorldNormals[v].GetSafeNormal();
			if (N.ContainsNaN() || N.Z < static_cast<double>(FMath::Clamp(Config.MinUpwardNormalDot, 0.1f, 0.99f))) continue;
			const FVector& P = Body.WorldPositions[v];
			const FIntPoint TopKey = CellXY(P.X, P.Y, TopCellCm);
			if (const double* Top = TopZ.Find(TopKey); Top && *Top > P.Z + TopLayerToleranceCm) continue;
			const TArray<int32>* Bucket = ClothCells.Find(CellXY(P.X, P.Y, ClothCellCm));
			if (!Bucket) continue;
			double BestGap = DBL_MAX;
			int32 BestTri = INDEX_NONE;
			for (int32 t : *Bucket)
			{
				double Z = 0.0;
				if (!HeightAt(
					Garment.WorldPositions[static_cast<int32>(Garment.Indices[t])],
					Garment.WorldPositions[static_cast<int32>(Garment.Indices[t + 1])],
					Garment.WorldPositions[static_cast<int32>(Garment.Indices[t + 2])], P.X, P.Y, Z)) continue;
				const double Gap = Z - P.Z;
				if (Gap >= -MaxClothBelowCm && Gap <= MaxClothAboveCm && Gap < BestGap)
				{
					BestGap = Gap;
					BestTri = t;
				}
			}
			if (BestGap > MaxClothAboveCm) continue;
			FSample S;
			S.Vert = v;
			S.P = P;
			S.N = N;
			S.GapCm = FMath::Max(0.0, BestGap);
			S.bHangs = Hangs(BestTri);
			const int32 Idx = Samples.Add(S);
			int32& Cur = SupportAt.FindOrAdd(TopKey, Idx);
			if (Samples[Cur].P.Z < P.Z) Cur = Idx;
		}
		// Skin under hanging cloth is not scored, but it still holds up cloth that bridges a hollow next to it.
		TArray<int32> Scored;
		for (int32 i = 0; i < Samples.Num(); ++i)
		{
			if (!Samples[i].bHangs) Scored.Add(i);
		}
		Out.SampleCount = Scored.Num();
		if (Scored.Num() < MinPatchSamples) return Out;

		// Height of the tightest straight span over the hollow containing S, from covered skin on opposite sides.
		auto BridgeHeightCm = [&](const FSample& S) -> double
		{
			static const double Dirs[4][2] = { { 1.0, 0.0 }, { 0.0, 1.0 }, { 0.70710678, 0.70710678 }, { 0.70710678, -0.70710678 } };
			double Best = 0.0;
			for (const double (&D)[2] : Dirs)
			{
				// Lateral slope of the skin at S, used to cancel the sideways offset of a support inside its 1 cm cell.
				const double LatSlope = -(S.N.X * -D[1] + S.N.Y * D[0]) / S.N.Z;
				double DistPos[BridgeReachCells];
				double RisePos[BridgeReachCells];
				double DistNeg[BridgeReachCells];
				double RiseNeg[BridgeReachCells];
				int32 NumPos = 0;
				int32 NumNeg = 0;
				for (int32 Step = 2; Step <= BridgeReachCells; ++Step)
				{
					for (int32 Side = 0; Side < 2; ++Side)
					{
						const double Along = (Side == 0 ? 1.0 : -1.0) * Step * TopCellCm;
						const int32* Hit = SupportAt.Find(CellXY(S.P.X + D[0] * Along, S.P.Y + D[1] * Along, TopCellCm));
						if (!Hit) continue;
						const FVector Rel = Samples[*Hit].P - S.P;
						const double Dist = FMath::Abs(Rel.X * D[0] + Rel.Y * D[1]);
						const double Lat = Rel.X * -D[1] + Rel.Y * D[0];
						if (Dist < 0.5) continue;
						const double Rise = Rel.Z - LatSlope * Lat;
						if (Side == 0) { DistPos[NumPos] = Dist; RisePos[NumPos++] = Rise; }
						else { DistNeg[NumNeg] = Dist; RiseNeg[NumNeg++] = Rise; }
					}
				}
				for (int32 i = 0; i < NumPos; ++i)
					for (int32 j = 0; j < NumNeg; ++j)
						Best = FMath::Max(Best, (RisePos[i] * DistNeg[j] + RiseNeg[j] * DistPos[i]) / (DistPos[i] + DistNeg[j]));
			}
			return Best;
		};

		TArray<FVector> Pts;
		TArray<float> LoftMm;
		TArray<float> RawMm;
		TArray<int32> Verts;
		const int32 Stride = FMath::Max(1, FMath::DivideAndRoundUp(Scored.Num(), MaxEvaluated));
		for (int32 i = 0; i < Scored.Num(); i += Stride)
		{
			const FSample& S = Samples[Scored[i]];
			const double BridgeCm = (S.GapCm > 0.1) ? BridgeHeightCm(S) : 0.0;
			Pts.Add(S.P);
			Verts.Add(S.Vert);
			RawMm.Add(static_cast<float>(S.GapCm * S.N.Z * 10.0));
			LoftMm.Add(static_cast<float>(FMath::Max(0.0, S.GapCm - BridgeCm) * S.N.Z * 10.0));
		}
		TArray<float> Sorted = LoftMm;
		Sorted.Sort();
		Out.LoftP90Mm = Sorted[FMath::Clamp(FMath::FloorToInt32(0.90f * static_cast<float>(Sorted.Num() - 1)), 0, Sorted.Num() - 1)];

		TArray<int32> Patch;
		if (!FindWorstPatchMedian(Pts, LoftMm, PatchCellCm, MinPatchSamples, Out.WorstPatchLoftMm, Patch))
		{
			// Body mesh too coarse for 6 cm patches: use the garment-wide P90 instead.
			Out.WorstPatchLoftMm = Out.LoftP90Mm;
			Patch.Reset();
			for (int32 i = 0; i < Pts.Num(); ++i)
			{
				if (LoftMm[i] >= Out.LoftP90Mm) Patch.Add(i);
			}
		}
		if (Patch.Num() > 0)
		{
			TArray<float> PatchRaw;
			int32 Worst = Patch[0];
			for (int32 k : Patch)
			{
				PatchRaw.Add(RawMm[k]);
				if (LoftMm[k] > LoftMm[Worst]) Worst = k;
			}
			PatchRaw.Sort();
			Out.WorstPatchRawGapMm = PatchRaw[PatchRaw.Num() / 2];
			Out.WorstBodyVertexIndex = Verts[Worst];
			Out.WorstLocationCm = Pts[Worst];
		}
		return Out;
	}

	FRawClothDepthResult EvaluateRawClothInsideBody(
		const FActualGpuMeshReadbackData& Body,
		const TArray<FVector>& ClothPoints,
		const TBitArray<>* OptionalFreeMask,
		const FActualGpuMeshReadbackData* OptionalRenderedGarment,
		float ToleranceMm)
	{
		FRawClothDepthResult Result;
		const TArray<FVector>& Verts = Body.WorldPositions;
		auto IsUsable = [&](uint32 V)
		{
			return Verts.IsValidIndex(V) && !Verts[V].ContainsNaN() &&
				(!Body.ValidSectionVertexMask.IsValidIndex(V) || Body.ValidSectionVertexMask[V]);
		};
		TArray<UE::Geometry::FIndex3i> Tris;
		Tris.Reserve(Body.Indices.Num() / 3);
		for (int32 T = 0; T + 2 < Body.Indices.Num(); T += 3)
		{
			const uint32 A = Body.Indices[T], B = Body.Indices[T + 1], C = Body.Indices[T + 2];
			if (A != B && B != C && C != A && IsUsable(A) && IsUsable(B) && IsUsable(C))
			{
				Tris.Emplace(static_cast<int32>(A), static_cast<int32>(B), static_cast<int32>(C));
			}
		}
		if (Tris.Num() < 4)
		{
			Result.Note = TEXT("The body has no readable triangles.");
			return Result;
		}

		UE::Geometry::FTriangleMeshAdapterd Mesh;
		Mesh.IsTriangle = [&Tris](int32 T) { return Tris.IsValidIndex(T); };
		Mesh.IsVertex = [&Verts](int32 V) { return Verts.IsValidIndex(V); };
		Mesh.MaxTriangleID = [&Tris]() { return Tris.Num(); };
		Mesh.MaxVertexID = [&Verts]() { return Verts.Num(); };
		Mesh.TriangleCount = [&Tris]() { return Tris.Num(); };
		Mesh.VertexCount = [&Verts]() { return Verts.Num(); };
		Mesh.GetChangeStamp = []() { return static_cast<uint64>(1); };
		Mesh.GetTriangle = [&Tris](int32 T) { return Tris[T]; };
		Mesh.GetVertex = [&Verts](int32 V) { return Verts[V]; };
		UE::Geometry::TMeshAABBTree3<UE::Geometry::FTriangleMeshAdapterd> Tree(&Mesh);
		UE::Geometry::TFastWindingTree<UE::Geometry::FTriangleMeshAdapterd> Winding(&Tree);

		const double ToleranceCm = FMath::Max(ToleranceMm, 0.0f) * 0.1;
		// Depth (cm) under the nearest skin, or 0 outside. The winding sign depends on triangle order, so only its size is used.
		auto DepthInside = [&](const FVector& P) -> double
		{
			if (P.ContainsNaN() || FMath::Abs(Winding.FastWindingNumber(P)) < 0.5) return 0.0;
			double DistSq = 0.0;
			return Tree.FindNearestTriangle(P, DistSq) == INDEX_NONE ? 0.0 : FMath::Sqrt(DistSq);
		};

		double Deepest = 0.0;
		for (int32 Point = 0; Point < ClothPoints.Num(); ++Point)
		{
			if (OptionalFreeMask && OptionalFreeMask->IsValidIndex(Point) && !(*OptionalFreeMask)[Point]) continue;
			++Result.FreePointCount;
			const double Depth = DepthInside(ClothPoints[Point]);
			if (Depth <= ToleranceCm) continue;
			++Result.InsidePointCount;
			if (Depth > Deepest)
			{
				Deepest = Depth;
				Result.DeepestLocationCm = ClothPoints[Point];
			}
		}
		if (Result.FreePointCount == 0)
		{
			Result.Note = TEXT("Every cloth point is pinned to the body.");
			return Result;
		}
		Result.bEvaluated = true;
		Result.DeepestMm = static_cast<float>(Deepest * 10.0);
		Result.InsidePct = 100.0f * Result.InsidePointCount / Result.FreePointCount;

		if (OptionalRenderedGarment)
		{
			const FActualGpuMeshReadbackData& Drawn = *OptionalRenderedGarment;
			double DrawnDeepest = 0.0;
			for (int32 V = 0; V < Drawn.WorldPositions.Num(); ++V)
			{
				if (Drawn.ValidSectionVertexMask.IsValidIndex(V) && !Drawn.ValidSectionVertexMask[V]) continue;
				const double Depth = DepthInside(Drawn.WorldPositions[V]);
				if (Depth <= ToleranceCm) continue;
				++Result.RenderedInsideVertexCount;
				DrawnDeepest = FMath::Max(DrawnDeepest, Depth);
			}
			Result.RenderedDeepestMm = static_cast<float>(DrawnDeepest * 10.0);
		}
		return Result;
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

		// Upward-facing loft must hold over two consecutive checkpoints, so cloth still falling into place is not flagged.
		for (int32 i = 0; i < Checkpoints.Num(); ++i)
		{
			const FUpwardSurfaceLoftResult& Cur = Checkpoints[i].UpwardLoft;
			if (Cur.SampleCount <= 0) continue;
			Report.PeakUpwardSurfaceLoftMm = FMath::Max(Report.PeakUpwardSurfaceLoftMm, Cur.WorstPatchLoftMm);
			Report.PeakUpwardSurfaceLoftP90Mm = FMath::Max(Report.PeakUpwardSurfaceLoftP90Mm, Cur.LoftP90Mm);
			if (i == 0 || Checkpoints[i - 1].UpwardLoft.SampleCount <= 0) continue;
			const float HeldMm = FMath::Min(Cur.WorstPatchLoftMm, Checkpoints[i - 1].UpwardLoft.WorstPatchLoftMm);
			if (HeldMm > Report.SustainedUpwardSurfaceLoftMm)
			{
				Report.SustainedUpwardSurfaceLoftMm = HeldMm;
				Report.WorstUpwardLoftCheckpoint = i;
				Report.WorstUpwardLoftNearestBone = Checkpoints[i].UpwardLoftNearestBone;
			}
		}

		// Raw cloth inside the body, with the same two-checkpoint rule.
		for (int32 i = 0; i < Checkpoints.Num(); ++i)
		{
			const FRawClothDepthResult& Cur = Checkpoints[i].RawDepth;
			if (!Cur.bEvaluated)
			{
				if (Report.RawClothDepthNote.IsEmpty()) Report.RawClothDepthNote = Cur.Note;
				continue;
			}
			Report.bRawClothDepthEvaluated = true;
			Report.PeakRawInsidePointCount = FMath::Max(Report.PeakRawInsidePointCount, Cur.InsidePointCount);
			Report.PeakRenderedInsideDepthMm = FMath::Max(Report.PeakRenderedInsideDepthMm, Cur.RenderedDeepestMm);
			if (Cur.DeepestMm > Report.PeakRawInsideDepthMm)
			{
				Report.PeakRawInsideDepthMm = Cur.DeepestMm;
				Report.DeepestRawNearestBone = Cur.NearestBone;
				Report.DeepestRawCheckpoint = i;
			}
			if (i > 0 && Checkpoints[i - 1].RawDepth.bEvaluated)
			{
				Report.SustainedRawInsidePct = FMath::Max(Report.SustainedRawInsidePct, FMath::Min(Cur.InsidePct, Checkpoints[i - 1].RawDepth.InsidePct));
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
		if (Config.MaxAllowedUpwardSurfaceLoftMm > 0.0f &&
			Report.SustainedUpwardSurfaceLoftMm > Config.MaxAllowedUpwardSurfaceLoftMm)
		{
			Report.FailureCodes.AddUnique(TEXT("EXTREME_POSE_UPWARD_SURFACE_GRAVITY_LOFT"));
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
		if (Config.MaxAllowedRawInsidePct > 0.0f && Report.SustainedRawInsidePct > Config.MaxAllowedRawInsidePct)
		{
			Report.FailureCodes.AddUnique(TEXT("CLOTH_SOLVER_INSIDE_BODY"));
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

		// In a running Play world, step the whole game and leave its own settings for the garment alone.
		FScopedPlayStepper PlayStepper;
		const bool bPlay = Config.bStepRealPlay && PlayStepper.Begin(LiveWorld, BodySkinned, GarmentSkinned);
		if (bPlay) PlayStepper.SetExpectedMotion(AnimDriver, ExtremePoseAnimation);

		FSkeletalAuditGuardOptions DriverOpts;
		DriverOpts.bEnableEditorAnimation = !bPlay;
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
		BodyOpts.bEnableEditorAnimation = !bPlay;
		BodyOpts.bEnableEditorCloth = !bPlay && (BodySkel == GarmentSkel);
		BodyOpts.bForceEnableAnimation = true;
		BodyOpts.bCreateTempClothActorsIfNeeded = (BodySkel == GarmentSkel);
		BodyOpts.bRecreateClothOnRestore = Config.bRestoreStateOnExit && (BodySkel == GarmentSkel);
		FScopedSkeletalAuditGuard BodyGuard(BodySkel, BodyOpts);

		FSkeletalAuditGuardOptions GarmOpts;
		GarmOpts.bEnableEditorAnimation = !bPlay;
		GarmOpts.bEnableEditorCloth = !bPlay;
		GarmOpts.bForceEnableAnimation = bScrubGarmentDirect || bTickGarmentAnimBp || (bHasExternalDriver && GarmentSkel == AnimDriver);
		GarmOpts.bCreateTempClothActorsIfNeeded = true;
		GarmOpts.bRecreateClothOnRestore = Config.bRestoreStateOnExit;
		FScopedSkeletalAuditGuard GarmGuard;
		if (bGarmentIsSeparateSkel && (!bPlay || bScrubGarmentDirect)) GarmGuard.Attach(GarmentSkel, GarmOpts);

		FScopedCompanionFaceSync CompanionFaceSync;
		if (!bPlay) CompanionFaceSync.Attach(BodySkinned, AnimDriver, &IntermediateAnimComps, GarmentSkinned);

		FScopedIntCVarOverrides ScopedClothSync(/*bInFlushBeforeAndAfter=*/false);
		if (!bPlay)
		{
			ScopedClothSync.OverrideInt(TEXT("p.ChaosCloth.UseTimeStepSmoothing"), 0);
			ScopedClothSync.OverrideInt(TEXT("p.ClothPhysics.WaitForParallelClothTask"), 0);
		}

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
		FScopedChaosClothSimInEditorGuard ChaosSimEditorGuard(bPlay ? nullptr : GarmentSkinned);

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
		const float SafeHz = bPlay ? FMath::Clamp(Config.PlayFps, 15.0f, 240.0f) : FMath::Clamp(Config.SubstepHz, 30.0f, 240.0f);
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
			if (bPlay)
			{
				if (USkeletalMeshComponent* D = WeakDriver.Get(); IsValid(D)) D->SetPosition(AnimT, false);
				if (USkeletalMeshComponent* G = WeakGarmSkel.Get(); bScrubGarmentDirect && IsValid(G)) G->SetPosition(AnimT, false);
				if (PlayStepper.StepFrame(Dt) && WeakGarmSkinned.IsValid() && (!WeakGarmSkel.IsValid() ||
					(!WeakGarmSkel->bDisableClothSimulation && !WeakGarmSkel->IsClothingSimulationSuspended() && WeakGarmSkel->GetClothingSimulationInteractor() != nullptr)))
				{
					Report.bSteppedLiveClothSimulation = true;
				}
				return;
			}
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
		if (bPlay)
		{
			PlayStepper.ResetCloth();
		}
		else if (USkinnedMeshComponent* GResetInit = WeakGarmSkinned.Get(); IsValid(GResetInit))
		{
			ResetClothSimulationAfterPoseRestore(GResetInit, SubDt);
		}
		if (USkinnedMeshComponent* BResetInit = WeakBodySkinned.Get(); !bPlay && IsValid(BResetInit) && BResetInit != WeakGarmSkinned.Get())
		{
			ResetClothSimulationAfterPoseRestore(BResetInit, SubDt);
		}

		// Gravity settle warmup at t = 0
		const int32 WarmSteps = FMath::Clamp(FMath::RoundToInt32(FMath::Max(Config.InitialSettleSec, 0.0f) * SafeHz), 1, 240);
		for (int32 w = 0; w < WarmSteps && (!bPlay || PlayStepper.IsActive()); ++w)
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
				for (int32 s = 1; s <= Steps && (!bPlay || PlayStepper.IsActive()); ++s)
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

			if (!WeakBodySkinned.IsValid() || !WeakGarmSkinned.IsValid() || (bPlay && !PlayStepper.IsActive())) break;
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

			TArray<FVector> RawPoints;
			TBitArray<> RawFree;
			if (BodySkinned != GarmentSkinned)
			{
				Samp.RawDepth.Note = ExtremePoseInternal::ReadRawClothPoints(WeakGarmSkel.Get(), RawPoints, RawFree);
			}

			// Cloth loft above any upward-facing skin. Region-agnostic: the same rule covers shoulders when standing, the
			// back when on all fours and the thighs when seated.
			if (BodySkinned != GarmentSkinned)
			{
				TArray<FVector> PinnedPoints;
				for (int32 Point = 0; Point < RawPoints.Num(); ++Point)
				{
					if (!RawFree[Point]) PinnedPoints.Add(RawPoints[Point]);
				}
				Samp.UpwardLoft = EvaluateUpwardSurfaceGravityLoft(BodyGeo, GarmGeo, Config, &PinnedPoints);
				if (Samp.UpwardLoft.WorstBodyVertexIndex != INDEX_NONE)
				{
					Samp.UpwardLoftNearestBone = FindNearestBoneName(WeakBodySkinned.Get(), Samp.UpwardLoft.WorstLocationCm);
				}
				if (Config.MaxAllowedUpwardSurfaceLoftMm > 0.0f && Samp.UpwardLoft.WorstPatchLoftMm > Config.MaxAllowedUpwardSurfaceLoftMm)
				{
					FOpticsVertexOffender Off;
					Off.VertexIndex = Samp.UpwardLoft.WorstBodyVertexIndex;
					Off.FrameIndex = cp;
					Off.IssueType = TEXT("UPWARD_SURFACE_GRAVITY_LOFT");
					Off.RegionName = Samp.UpwardLoftNearestBone;
					Off.BoneName = Samp.UpwardLoftNearestBone;
					Off.LocationCm = Samp.UpwardLoft.WorstLocationCm;
					Off.SeverityMm = Samp.UpwardLoft.WorstPatchLoftMm;
					Off.SecondaryMetricMm = Samp.UpwardLoft.WorstPatchRawGapMm;
					Off.Detail = FString::Printf(
						TEXT("cp=%d(t=%.2fs) cloth floats %.1fmm above upward-facing skin (raw gap %.1fmm) near bone %s World=(%.1f,%.1f,%.1f)"),
						cp, TargetT, Off.SeverityMm, Off.SecondaryMetricMm, *Off.BoneName, Off.LocationCm.X, Off.LocationCm.Y, Off.LocationCm.Z);
					PushBoundedOpticsOffender(AllOffenders, MoveTemp(Off), 32);
				}
			}

			// Cloth the solver left inside the body, read from the simulation itself so that a GPU clean-up pass cannot hide it.
			if (BodySkinned != GarmentSkinned)
			{
				if (Samp.RawDepth.Note.IsEmpty())
				{
					Samp.RawDepth = EvaluateRawClothInsideBody(BodyGeo, RawPoints, &RawFree, &GarmGeo, Config.RawInsideToleranceMm);
				}
				if (Samp.RawDepth.InsidePointCount > 0)
				{
					Samp.RawDepth.NearestBone = FindNearestBoneName(WeakBodySkinned.Get(), Samp.RawDepth.DeepestLocationCm);
				}
				if (Config.MaxAllowedRawInsidePct > 0.0f && Samp.RawDepth.InsidePct > Config.MaxAllowedRawInsidePct)
				{
					FOpticsVertexOffender Off;
					Off.FrameIndex = cp;
					Off.IssueType = TEXT("CLOTH_SOLVER_INSIDE_BODY");
					Off.RegionName = Samp.RawDepth.NearestBone;
					Off.BoneName = Samp.RawDepth.NearestBone;
					Off.LocationCm = Samp.RawDepth.DeepestLocationCm;
					Off.SeverityMm = Samp.RawDepth.DeepestMm;
					Off.SecondaryMetricMm = Samp.RawDepth.RenderedDeepestMm;
					Off.Detail = FString::Printf(
						TEXT("cp=%d(t=%.2fs) %d of %d free cloth points inside the body, up to %.1fmm deep near bone %s (drawn garment up to %.1fmm)"),
						cp, TargetT, Samp.RawDepth.InsidePointCount, Samp.RawDepth.FreePointCount, Off.SeverityMm, *Off.BoneName, Off.SecondaryMetricMm);
					PushBoundedOpticsOffender(AllOffenders, MoveTemp(Off), 32);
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
		FinalReport.Play = PlayStepper.GetStats();
		ApplyPlayStepVerdict(FinalReport.Play, FinalReport.bPassed, FinalReport.FailureCode, FinalReport.FailureCodes);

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
			TEXT("[AgentDataOptics — ExtremePose] %s (%s) Body=%s Garment=%s Anim=%s Style=%s Checkpoints=%d RHI=%s LiveCloth=%d | PeakPitch=%.1fdeg Hip=%.1fdeg Knee=%.1fdeg | GravTent=%.1fmm RearDrop=%.1fdeg(InfoExp=%.1fmm) RearShelf=%.1fmm UpLoft=%.1fmm(At=%s) PelvBal=%.1fmm | FloorSub=%.1fmm(Pool=%.1fcm,HemSelfInt=%d) HandGap=%.1fmm(Thumb=%.1fmm) StandSnap=%.1fmm(ResRise=%.1fmm) | PokeSeat=%d UpperAxilla=%d Knee=%d | RawInside=%.2f%%(Peak=%dpts,%.1fmm;Drawn=%.1fmm) RealPlay=%d"),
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
			FinalReport.SustainedUpwardSurfaceLoftMm,
			*FinalReport.WorstUpwardLoftNearestBone,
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
			FinalReport.PeakKneeOrShinPokeVertCount,
			FinalReport.SustainedRawInsidePct,
			FinalReport.PeakRawInsidePointCount,
			FinalReport.PeakRawInsideDepthMm,
			FinalReport.PeakRenderedInsideDepthMm,
			FinalReport.Play.bSteppedRealPlay ? 1 : 0);
		ExtremePoseInternal::PopulateReportJson(FinalReport);
		return FinalReport;
	}

	namespace OpenNecklineInternal
	{
		static void PopulateOpenNecklineJson(FOpenNecklineOpticsReport& Report)
		{
			TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
			Root->SetBoolField(TEXT("passed"), Report.bPassed);
			Root->SetStringField(TEXT("failure_code"), Report.FailureCode);
			TArray<TSharedPtr<FJsonValue>> Codes;
			for (const FString& C : Report.FailureCodes) Codes.Add(MakeShared<FJsonValueString>(C));
			Root->SetArrayField(TEXT("failure_codes"), Codes);
			Root->SetBoolField(TEXT("used_hardware_rhi"), Report.bUsedHardwareRhi);
			Root->SetBoolField(TEXT("stepped_live_cloth_simulation"), Report.bSteppedLiveClothSimulation);
			Root->SetBoolField(TEXT("used_gpu_vram_checkpoints"), Report.bUsedGpuVramCheckpoints);
			Root->SetStringField(TEXT("body_target"), Report.BodyTargetName);
			Root->SetStringField(TEXT("garment_target"), Report.GarmentTargetName);
			Root->SetStringField(TEXT("animation_name"), Report.AnimationName);
			Root->SetNumberField(TEXT("evaluated_checkpoint_count"), Report.EvaluatedCheckpointCount);
			Root->SetNumberField(TEXT("total_simulated_substeps"), Report.TotalSimulatedSubsteps);
			Root->SetNumberField(TEXT("detected_neckline_rim_vertex_count"), Report.DetectedNecklineRimVertexCount);
			Root->SetNumberField(TEXT("anterior_rim_vertex_count"), Report.AnteriorRimVertexCount);
			Root->SetNumberField(TEXT("shoulder_saddle_vertex_count"), Report.ShoulderSaddleVertexCount);
			Root->SetNumberField(TEXT("peak_torso_pitch_from_up_deg"), Report.PeakTorsoPitchFromUpDeg);
			Root->SetNumberField(TEXT("peak_torso_axial_twist_deg"), Report.PeakTorsoAxialTwistDeg);
			Root->SetBoolField(TEXT("reached_forward_lean_phase"), Report.bReachedForwardLeanPhase);
			Root->SetBoolField(TEXT("reached_standup_recovery_phase"), Report.bReachedStandUpRecoveryPhase);
			Root->SetNumberField(TEXT("peak_shoulder_saddle_gap_p90_mm"), Report.PeakShoulderSaddleGapP90Mm);
			Root->SetNumberField(TEXT("peak_anterior_neckline_gape_mm"), Report.PeakAnteriorNecklineGapeMm);
			Root->SetNumberField(TEXT("min_rim_to_apex_margin_mm"), Report.MinRimToApexMarginMm);
			Root->SetNumberField(TEXT("peak_rim_single_step_snap_mm"), Report.PeakRimSingleStepSnapMm);
			Root->SetNumberField(TEXT("peak_rim_apex_snag_kink_deg"), Report.PeakRimApexSnagKinkDeg);
			Root->SetNumberField(TEXT("peak_rim_edge_breast_pierce_count"), Report.PeakRimEdgeBreastPierceCount);
			Root->SetNumberField(TEXT("worst_rim_edge_pierce_depth_mm"), Report.WorstRimEdgePierceDepthMm);
			Root->SetBoolField(TEXT("detected_apex_grazing"), Report.bDetectedApexGrazing);
			Root->SetBoolField(TEXT("detected_rim_slipped_past_apex"), Report.bDetectedRimSlippedPastApex);
			Root->SetBoolField(TEXT("recovered_cleanly_on_standup"), Report.bRecoveredCleanlyOnStandUp);
			Root->SetBoolField(TEXT("honestly_caught_under_bust_on_standup"), Report.bHonestlyCaughtUnderBustOnStandUp);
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

		// Exact 3D Möller-Trumbore segment [A, B] vs triangle (P0, P1, P2) intersection returning t in [0.02, 0.98]
		static bool SegmentHitsTriangleStrict(
			const FVector& A,
			const FVector& B,
			const FVector& P0,
			const FVector& P1,
			const FVector& P2,
			double& OutT,
			FVector& OutHit)
		{
			const FVector Dir = B - A;
			const FVector E1 = P1 - P0;
			const FVector E2 = P2 - P0;
			const FVector PVec = FVector::CrossProduct(Dir, E2);
			const double Det = FVector::DotProduct(E1, PVec);
			if (FMath::Abs(Det) < 1.0e-8) return false;
			const double InvDet = 1.0 / Det;
			const FVector TVec = A - P0;
			const double U = FVector::DotProduct(TVec, PVec) * InvDet;
			if (U < -1.0e-4 || U > 1.0001) return false;
			const FVector QVec = FVector::CrossProduct(TVec, E1);
			const double V = FVector::DotProduct(Dir, QVec) * InvDet;
			if (V < -1.0e-4 || (U + V) > 1.0001) return false;
			const double T = FVector::DotProduct(E2, QVec) * InvDet;
			if (T >= 0.02 && T <= 0.98)
			{
				OutT = T;
				OutHit = A + Dir * T;
				return true;
			}
			return false;
		}

		static bool ComposeOpenNecklineStripPng(
			const FString& OutputPath,
			int32 PanelRes,
			const FOpenNecklineOpticsReport& Report,
			const TArray<FVector>& UprightBody,
			const TArray<FVector>& UprightRim,
			const TArray<FVector>& LeanBody,
			const TArray<FVector>& LeanRim,
			const FVector& LeanLeftApex,
			const FVector& LeanRightApex,
			const FVector& FwdAxis,
			const FVector& LeftAxis,
			const FVector& UpAxis)
		{
			const int32 Res = FMath::Clamp(PanelRes, 192, 1024);
			const int32 FooterH = 68;
			const int32 W = Res * 4;
			const int32 H = Res + FooterH;
			TArray<FColor> Canvas;
			Canvas.Init(FColor(14, 17, 23, 255), W * H);
			for (int32 y = Res; y < H; ++y)
			{
				for (int32 x = 0; x < W; ++x) Canvas[y * W + x] = FColor(10, 12, 17, 255);
			}

			auto ProjectCloud = [&](int32 PanelIdx, const TArray<FVector>& BodyPts, const TArray<FVector>& RimPts,
				const FVector& AxisH, const FVector& AxisV, const TCHAR* Title, FColor RimCol,
				const FVector* OptApexL, const FVector* OptApexR)
			{
				const int32 X0 = PanelIdx * Res;
				FBox2D Box(ForceInit);
				for (const FVector& P : BodyPts) Box += FVector2D(FVector::DotProduct(P, AxisH), FVector::DotProduct(P, AxisV));
				for (const FVector& P : RimPts) Box += FVector2D(FVector::DotProduct(P, AxisH), FVector::DotProduct(P, AxisV));
				if (!Box.bIsValid) return;
				const FVector2D Sz = Box.GetSize();
				const double Span = FMath::Max(FMath::Max(Sz.X, Sz.Y), 10.0) * 1.15;
				const FVector2D Ctr = Box.GetCenter();
				auto MapPt = [&](const FVector& P, int32& OX, int32& OY)
				{
					const double NX = (FVector::DotProduct(P, AxisH) - Ctr.X) / Span + 0.5;
					const double NY = (FVector::DotProduct(P, AxisV) - Ctr.Y) / Span + 0.5;
					OX = FMath::Clamp(X0 + 12 + FMath::RoundToInt(NX * (Res - 24)), X0 + 2, X0 + Res - 3);
					OY = FMath::Clamp(28 + FMath::RoundToInt((1.0 - NY) * (Res - 40)), 26, Res - 4);
				};
				for (int32 i = 0; i < BodyPts.Num(); i += FMath::Max(1, BodyPts.Num() / 3000))
				{
					int32 PX = 0, PY = 0;
					MapPt(BodyPts[i], PX, PY);
					Canvas[PY * W + PX] = FColor(72, 92, 118, 255);
				}
				auto DrawDot = [&](int32 CX, int32 CY, int32 Rad, const FColor& Col)
				{
					const int32 R2 = Rad * Rad;
					for (int32 DY = -Rad; DY <= Rad; ++DY)
					{
						const int32 PY = CY + DY;
						if (PY < 0 || PY >= H) continue;
						for (int32 DX = -Rad; DX <= Rad; ++DX)
						{
							if (DX * DX + DY * DY > R2) continue;
							const int32 PX = CX + DX;
							if (PX >= 0 && PX < W) Canvas[PY * W + PX] = Col;
						}
					}
				};
				for (int32 i = 0; i < RimPts.Num(); ++i)
				{
					int32 AX = 0, AY = 0;
					MapPt(RimPts[i], AX, AY);
					DrawDot(AX, AY, 2, RimCol);
					if (i + 1 < RimPts.Num() && FVector::DistSquared(RimPts[i], RimPts[i + 1]) <= 6.0 * 6.0)
					{
						int32 BX = 0, BY = 0;
						MapPt(RimPts[i + 1], BX, BY);
						DrawLineSegment(Canvas, W, H, AX, AY, BX, BY, RimCol, 2);
					}
				}
				if (OptApexL && !OptApexL->IsNearlyZero())
				{
					int32 AX = 0, AY = 0;
					MapPt(*OptApexL, AX, AY);
					DrawDot(AX, AY, 4, FColor(255, 84, 145, 255));
				}
				if (OptApexR && !OptApexR->IsNearlyZero())
				{
					int32 AX = 0, AY = 0;
					MapPt(*OptApexR, AX, AY);
					DrawDot(AX, AY, 4, FColor(255, 84, 145, 255));
				}
				DrawBitmapText(Canvas, W, H, Title, X0 + 8, 8, FColor(240, 244, 252, 255), (Res >= 280) ? 2 : 1);
			};

			ProjectCloud(0, UprightBody, UprightRim, FwdAxis, UpAxis, TEXT("1 UPRIGHT RIM"), FColor(100, 210, 255, 255), nullptr, nullptr);
			ProjectCloud(1, LeanBody, LeanRim, FwdAxis, UpAxis, TEXT("2 LEAN GAPE SIDE"), FColor(255, 200, 72, 255), &LeanLeftApex, &LeanRightApex);
			ProjectCloud(2, LeanBody, LeanRim, LeftAxis, UpAxis, TEXT("3 FRONT RIM+APEX"), FColor(120, 240, 155, 255), &LeanLeftApex, &LeanRightApex);

			// Panel 4: Multi-curve checkpoint timeline (Pitch deg, Anterior Gape mm, Min Margin mm, Snap mm)
			const int32 P4X0 = Res * 3;
			DrawBitmapText(Canvas, W, H, TEXT("4 GAPE/GLIDE TIMELINE"), P4X0 + 8, 8, FColor(240, 244, 252, 255), (Res >= 280) ? 2 : 1);
			const int32 GX0 = P4X0 + 18, GX1 = P4X0 + Res - 14;
			const int32 GY0 = 38, GY1 = Res - 44;
			if (Report.Checkpoints.Num() >= 2 && GX1 > GX0 + 10 && GY1 > GY0 + 10)
			{
				const float MaxY = FMath::Max3(30.0f, Report.PeakAnteriorNecklineGapeMm * 1.15f, Report.PeakRimSingleStepSnapMm * 1.15f);
				auto PlotCurve = [&](TFunctionRef<float(const FOpenNecklineCheckpointSample&)> ValFn, FColor Col)
				{
					const int32 N = Report.Checkpoints.Num();
					for (int32 i = 0; i + 1 < N; ++i)
					{
						const int32 X1 = GX0 + FMath::RoundToInt((static_cast<float>(i) / (N - 1)) * (GX1 - GX0));
						const int32 X2 = GX0 + FMath::RoundToInt((static_cast<float>(i + 1) / (N - 1)) * (GX1 - GX0));
						const float V1 = FMath::Clamp(ValFn(Report.Checkpoints[i]) / MaxY, 0.0f, 1.0f);
						const float V2 = FMath::Clamp(ValFn(Report.Checkpoints[i + 1]) / MaxY, 0.0f, 1.0f);
						const int32 Y1 = GY1 - FMath::RoundToInt(V1 * (GY1 - GY0));
						const int32 Y2 = GY1 - FMath::RoundToInt(V2 * (GY1 - GY0));
						DrawLineSegment(Canvas, W, H, X1, Y1, X2, Y2, Col, 2);
					}
				};
				PlotCurve([](const auto& S) { return S.TorsoPitchFromUpDeg * 0.5f; }, FColor(110, 185, 255, 255));
				PlotCurve([](const auto& S) { return S.AnteriorNecklineGapeMm; }, FColor(120, 240, 155, 255));
				PlotCurve([](const auto& S) { return S.RimSingleStepSnapMm; }, FColor(255, 110, 110, 255));
				DrawBitmapText(Canvas, W, H, TEXT("BLU=PITCH/2 GRN=GAPE RED=SNAP"), GX0, GY1 + 10, FColor(195, 210, 228, 255), 1);
				DrawBitmapText(Canvas, W, H, FString::Printf(TEXT("MAX=%.0fMM PIERCE=%d"), MaxY, Report.PeakRimEdgeBreastPierceCount), GX0, GY1 + 24, FColor(220, 232, 245, 255), 1);
			}
			for (int32 p = 0; p < 4; ++p)
			{
				DrawRectOutline(Canvas, W, H, p * Res, 0, (p + 1) * Res - 1, Res - 1, FColor(58, 66, 82, 255), 2);
			}
			const FColor StatusCol = Report.bPassed ? FColor(84, 232, 136, 255) : FColor(255, 96, 96, 255);
			const FString L1 = FString::Printf(TEXT("OPEN NECKLINE %s (%s) PITCH=%.1fDEG TWIST=%.1fDEG GAPE=%.1fMM SHLDR=%.1fMM"),
				Report.bPassed ? TEXT("PASS") : TEXT("FAIL"), *Report.FailureCode,
				Report.PeakTorsoPitchFromUpDeg, Report.PeakTorsoAxialTwistDeg,
				Report.PeakAnteriorNecklineGapeMm, Report.PeakShoulderSaddleGapP90Mm);
			const FString L2 = FString::Printf(TEXT("MINMARGIN=%+.1fMM SNAP=%.1fMM KINK=%.1fDEG PIERCE=%d(%.1fMM) SLIP=%d CATCH=%d"),
				Report.MinRimToApexMarginMm, Report.PeakRimSingleStepSnapMm, Report.PeakRimApexSnagKinkDeg,
				Report.PeakRimEdgeBreastPierceCount, Report.WorstRimEdgePierceDepthMm,
				Report.bDetectedRimSlippedPastApex ? 1 : 0, Report.bHonestlyCaughtUnderBustOnStandUp ? 1 : 0);
			DrawBitmapText(Canvas, W, H, L1, 12, Res + 12, StatusCol, (L1.Len() * 12 + 24 <= W) ? 2 : 1);
			DrawBitmapText(Canvas, W, H, L2, 12, Res + 38, FColor(210, 218, 230, 255), (L2.Len() * 12 + 24 <= W) ? 2 : 1);
			const FString OutDir = FPaths::GetPath(OutputPath);
			if (!OutDir.IsEmpty()) IFileManager::Get().MakeDirectory(*OutDir, true);
			return SaveColorBufferToPng(OutputPath, W, H, Canvas);
		}
	} // namespace OpenNecklineInternal

	FOpenNecklineOpticsReport EvaluateOpenNecklineFromCheckpoints(
		const TArray<FOpenNecklineCheckpointSample>& Checkpoints,
		const FOpenNecklineOpticsConfig& Config)
	{
		FOpenNecklineOpticsReport Report;
		Report.Checkpoints = Checkpoints;
		Report.EvaluatedCheckpointCount = Checkpoints.Num();
		if (Checkpoints.Num() < 2)
		{
			Report.bPassed = false;
			Report.FailureCode = TEXT("OPEN_NECKLINE_INVALID_INPUT");
			Report.FailureCodes.AddUnique(TEXT("OPEN_NECKLINE_INVALID_INPUT"));
			OpenNecklineInternal::PopulateOpenNecklineJson(Report);
			return Report;
		}

		float MinMargin = FLT_MAX;
		int32 PeakLeanIdx = 0;
		float PeakLeanPitch = 0.0f;
		bool bSlippedL = false, bSlippedR = false;
		bool bStandUpPhaseThrough = false;

		for (int32 i = 0; i < Checkpoints.Num(); ++i)
		{
			const FOpenNecklineCheckpointSample& S = Checkpoints[i];
			Report.PeakTorsoPitchFromUpDeg = FMath::Max(Report.PeakTorsoPitchFromUpDeg, S.TorsoPitchFromUpDeg);
			Report.PeakTorsoAxialTwistDeg = FMath::Max(Report.PeakTorsoAxialTwistDeg, S.TorsoAxialTwistDeg);
			Report.PeakShoulderSaddleGapP90Mm = FMath::Max(Report.PeakShoulderSaddleGapP90Mm, S.ShoulderSaddleGapP90Mm);
			Report.PeakRimSingleStepSnapMm = FMath::Max(Report.PeakRimSingleStepSnapMm, S.RimSingleStepSnapMm);
			Report.PeakRimApexSnagKinkDeg = FMath::Max(Report.PeakRimApexSnagKinkDeg, S.RimApexSnagKinkDeg);
			Report.PeakRimEdgeBreastPierceCount = FMath::Max(Report.PeakRimEdgeBreastPierceCount, S.RimEdgeBreastPierceCount);
			Report.WorstRimEdgePierceDepthMm = FMath::Max(Report.WorstRimEdgePierceDepthMm, S.WorstRimEdgePierceDepthMm);

			const float CurMinMargin = FMath::Min(S.LeftRimToApexMarginMm, S.RightRimToApexMarginMm);
			MinMargin = FMath::Min(MinMargin, CurMinMargin);

			if (S.bAnySideGrazingApex || FMath::Abs(S.LeftRimToApexMarginMm) <= 12.0f || FMath::Abs(S.RightRimToApexMarginMm) <= 12.0f)
			{
				Report.bDetectedApexGrazing = true;
			}
			if (S.bAnySideSlippedPastApex || S.LeftRimToApexMarginMm < -12.0f || S.RightRimToApexMarginMm < -12.0f)
			{
				Report.bDetectedRimSlippedPastApex = true;
				if (S.LeftRimToApexMarginMm < -12.0f) bSlippedL = true;
				if (S.RightRimToApexMarginMm < -12.0f) bSlippedR = true;
			}

			if (S.TorsoPitchFromUpDeg >= Config.MinTorsoPitchForGapeDeg && S.bTorsoFacingDown)
			{
				Report.bReachedForwardLeanPhase = true;
				Report.PeakAnteriorNecklineGapeMm = FMath::Max(Report.PeakAnteriorNecklineGapeMm, S.AnteriorNecklineGapeMm);
				if (S.TorsoPitchFromUpDeg > PeakLeanPitch)
				{
					PeakLeanPitch = S.TorsoPitchFromUpDeg;
					PeakLeanIdx = i;
				}
			}
		}
		Report.MinRimToApexMarginMm = (MinMargin < FLT_MAX * 0.5f) ? MinMargin : 0.0f;

		// Stand-up recovery phase: after PeakLeanIdx, torso returns near upright (<= 20 deg pitch)
		if (Report.bReachedForwardLeanPhase)
		{
			// Track slip monotonically up to each stand-up checkpoint so a late slip NEVER retroactively flags an earlier snap!
			bool bSawSlipLSoFar = false;
			bool bSawSlipRSoFar = false;
			for (int32 i = 0; i <= PeakLeanIdx && i < Checkpoints.Num(); ++i)
			{
				if (Checkpoints[i].LeftRimToApexMarginMm < -12.0f) bSawSlipLSoFar = true;
				if (Checkpoints[i].RightRimToApexMarginMm < -12.0f) bSawSlipRSoFar = true;
			}
			bool bStandUpHadPierceOrSnapAfterSlip = false;
			bool bStandUpRecoveredAfterSlip = false;
			for (int32 i = PeakLeanIdx + 1; i < Checkpoints.Num(); ++i)
			{
				const FOpenNecklineCheckpointSample& Prev = Checkpoints[i - 1];
				const FOpenNecklineCheckpointSample& Cur = Checkpoints[i];
				if (Cur.TorsoPitchFromUpDeg <= 20.0f)
				{
					Report.bReachedStandUpRecoveryPhase = true;
				}
				const bool bEdgePierceViolation = (Config.MaxAllowedRimEdgePierceCount >= 0 && Cur.RimEdgeBreastPierceCount > Config.MaxAllowedRimEdgePierceCount);
				const bool bSnapViolation = (Config.MaxAllowedRimSingleStepSnapMm > 0.0f && Cur.RimSingleStepSnapMm > Config.MaxAllowedRimSingleStepSnapMm);
				const bool bHasStepViolation = bEdgePierceViolation || bSnapViolation;

				// Detect illegal single-step OR multi-step phase-through re-cover on stand-up:
				// rim had ALREADY slipped past apex (< -12 mm) and re-covers (> +10 mm) during/by stand-up with pierce or snap!
				const bool bLeftTeleportedBack = (Prev.LeftRimToApexMarginMm < -12.0f && Cur.LeftRimToApexMarginMm > 10.0f);
				const bool bRightTeleportedBack = (Prev.RightRimToApexMarginMm < -12.0f && Cur.RightRimToApexMarginMm > 10.0f);
				if ((bLeftTeleportedBack || bRightTeleportedBack) && bHasStepViolation)
				{
					bStandUpPhaseThrough = true;
				}
				if ((bSawSlipLSoFar || bSawSlipRSoFar) && bHasStepViolation)
				{
					bStandUpHadPierceOrSnapAfterSlip = true;
				}
				if ((bSawSlipLSoFar && Cur.LeftRimToApexMarginMm > 10.0f) ||
					(bSawSlipRSoFar && Cur.RightRimToApexMarginMm > 10.0f))
				{
					bStandUpRecoveredAfterSlip = true;
				}
				if (Cur.LeftRimToApexMarginMm < -12.0f) bSawSlipLSoFar = true;
				if (Cur.RightRimToApexMarginMm < -12.0f) bSawSlipRSoFar = true;
			}
			if (bStandUpHadPierceOrSnapAfterSlip && bStandUpRecoveredAfterSlip)
			{
				bStandUpPhaseThrough = true;
			}

			if (Report.bReachedStandUpRecoveryPhase)
			{
				const FOpenNecklineCheckpointSample& FinalS = Checkpoints.Last();
				const bool bFinalCaughtL = bSlippedL && (FinalS.LeftRimToApexMarginMm < 0.0f);
				const bool bFinalCaughtR = bSlippedR && (FinalS.RightRimToApexMarginMm < 0.0f);
				if ((bFinalCaughtL || bFinalCaughtR) && !bStandUpPhaseThrough && Report.PeakRimEdgeBreastPierceCount == 0)
				{
					Report.bHonestlyCaughtUnderBustOnStandUp = true;
				}
				else if (!bStandUpPhaseThrough && FinalS.LeftRimToApexMarginMm >= 0.0f && FinalS.RightRimToApexMarginMm >= 0.0f)
				{
					Report.bRecoveredCleanlyOnStandUp = true;
				}
			}
		}

		// Evaluate deterministic failure gates (honest slip/catch-under-bust NEVER fails!)
		if (Config.MaxAllowedShoulderSaddleGapMm > 0.0f && Report.PeakShoulderSaddleGapP90Mm > Config.MaxAllowedShoulderSaddleGapMm)
		{
			Report.FailureCodes.AddUnique(TEXT("NECKLINE_SHOULDER_SADDLE_FLOATING"));
		}
		if (Report.bReachedForwardLeanPhase && Config.MinExpectedAnteriorGapeMm > 0.0f &&
			Report.PeakAnteriorNecklineGapeMm < Config.MinExpectedAnteriorGapeMm)
		{
			Report.FailureCodes.AddUnique(TEXT("NECKLINE_ANTERIOR_GAPE_FROZEN_BY_PINNING"));
		}
		if (Config.MaxAllowedRimSingleStepSnapMm > 0.0f && Report.PeakRimSingleStepSnapMm > Config.MaxAllowedRimSingleStepSnapMm)
		{
			Report.FailureCodes.AddUnique(TEXT("NECKLINE_RIM_DEFORMER_TELEPORT_SNAP"));
		}
		if (Config.MaxAllowedRimSnagKinkDeg > 0.0f && Report.PeakRimApexSnagKinkDeg > Config.MaxAllowedRimSnagKinkDeg)
		{
			Report.FailureCodes.AddUnique(TEXT("NECKLINE_RIM_APEX_VHOOK_SNAG"));
		}
		if (Config.MaxAllowedRimEdgePierceCount >= 0 && Report.PeakRimEdgeBreastPierceCount > Config.MaxAllowedRimEdgePierceCount)
		{
			Report.FailureCodes.AddUnique(TEXT("NECKLINE_RIM_BREAST_PHASE_THROUGH"));
		}
		if (bStandUpPhaseThrough)
		{
			Report.FailureCodes.AddUnique(TEXT("NECKLINE_RIM_STANDUP_PHASE_THROUGH"));
		}

		Report.bPassed = (Report.FailureCodes.Num() == 0);
		Report.FailureCode = Report.bPassed ? TEXT("NONE") : Report.FailureCodes[0];
		OpenNecklineInternal::PopulateOpenNecklineJson(Report);
		return Report;
	}

	FOpenNecklineOpticsReport RunOpenNecklineLeanAndRimGlideOptics(
		UObject* BodyMeshOrComponent,
		UObject* GarmentMeshOrComponent,
		UAnimSequenceBase* LeanTaskAnimation,
		const FOpenNecklineOpticsConfig& Config)
	{
		FOpenNecklineOpticsReport Report;
		auto FailWith = [&](const TCHAR* Code, const FString& Msg) -> FOpenNecklineOpticsReport
		{
			Report.bPassed = false;
			Report.FailureCode = Code;
			Report.FailureCodes.AddUnique(Code);
			Report.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — OpenNeckline] FAIL (%s): %s"), Code, *Msg);
			OpenNecklineInternal::PopulateOpenNecklineJson(Report);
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

		if (!IsValid(BodySkinned) || !IsValid(GarmentSkinned) || !IsValid(LeanTaskAnimation) ||
			BodySkinned->IsTemplate() || GarmentSkinned->IsTemplate() || LeanTaskAnimation->IsTemplate() ||
			!BodySkinned->IsRegistered() || !GarmentSkinned->IsRegistered())
		{
			return FailWith(TEXT("OPEN_NECKLINE_INVALID_INPUT"), TEXT("Body, Garment, and LeanTaskAnimation must be live valid registered targets."));
		}
		if (LeanTaskAnimation->IsA<UAnimMontage>() || LeanTaskAnimation->IsValidAdditive() || LeanTaskAnimation->GetPlayLength() <= 0.01f)
		{
			return FailWith(TEXT("OPEN_NECKLINE_INVALID_INPUT"), TEXT("LeanTaskAnimation must be a non-additive UAnimSequenceBase with PlayLength > 0.01s."));
		}
		UWorld* LiveWorld = GarmentSkinned->GetWorld() ? GarmentSkinned->GetWorld() : BodySkinned->GetWorld();
		if (!IsValid(LiveWorld) || !IsValid(BodySkel) || !BodySkel->GetSkeletalMeshAsset())
		{
			return FailWith(TEXT("OPEN_NECKLINE_INVALID_INPUT"), TEXT("Components must belong to a valid UWorld with a valid Body USkeletalMesh."));
		}

		Report.BodyTargetName = BodySkinned->GetName();
		Report.GarmentTargetName = GarmentSkinned->GetName();
		Report.AnimationName = LeanTaskAnimation->GetName();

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

		const IConsoleVariable* ForceLodCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.SkeletalMeshForceLOD"));
		const bool bGlobalForceLodActive = (ForceLodCVar != nullptr && ForceLodCVar->GetInt() >= 0);
		const int32 PrevBodyForcedLod = BodySkinned->GetForcedLOD();
		const int32 PrevGarmForcedLod = GarmentSkinned->GetForcedLOD();
		const bool bForceSpecificLod = (!bGlobalForceLodActive && Config.ActiveLOD >= 0);
		auto SyncAllLodStatuses = [](USkinnedMeshComponent* BComp, USkinnedMeshComponent* GComp)
		{
			if (IsValid(BComp)) BComp->UpdateLODStatus();
			if (IsValid(GComp) && GComp != BComp) GComp->UpdateLODStatus();
		};
		if (bForceSpecificLod)
		{
			BodySkinned->SetForcedLOD(Config.ActiveLOD + 1);
			if (GarmentSkinned != BodySkinned) GarmentSkinned->SetForcedLOD(Config.ActiveLOD + 1);
		}
		SyncAllLodStatuses(BodySkinned, GarmentSkinned);

		// Exclude distal arms/hands/head (so forward-reaching dishwashing forearms never false-trigger breast pierce),
		// while KEEPING clavicle/shoulder/neck vertices intact so shoulder-saddle clearance measures against real shoulder skin!
		auto IsDistalArmOrHeadBone = [](const FString& Low) -> bool
		{
			if (Low.Contains(TEXT("clavicle")) || Low.Contains(TEXT("neck")) || Low.Contains(TEXT("pec"))) return false;
			return Low.Contains(TEXT("arm")) || Low.Contains(TEXT("hand")) || Low.Contains(TEXT("wrist")) ||
				Low.Contains(TEXT("finger")) || Low.Contains(TEXT("thumb")) || Low.Contains(TEXT("index")) ||
				Low.Contains(TEXT("middle")) || Low.Contains(TEXT("ring")) || Low.Contains(TEXT("pinky")) ||
				Low.Contains(TEXT("head")) || Low.Contains(TEXT("face")) || Low.Contains(TEXT("jaw"));
		};
		TBitArray<> BodyArmHeadVertMask, GarmArmHeadVertMask;
		ExtremePoseInternal::BuildBonePredicateVertexMask(BodySkinned->GetSkinnedAsset(), FMath::Max(0, Config.ActiveLOD), IsDistalArmOrHeadBone, BodyArmHeadVertMask);
		ExtremePoseInternal::BuildBonePredicateVertexMask(GarmentSkinned->GetSkinnedAsset(), FMath::Max(0, Config.ActiveLOD), IsDistalArmOrHeadBone, GarmArmHeadVertMask);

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
					if (S.bPlay) C->Play(S.bLoop); else C->Stop();
				}
				else
				{
					C->AnimationData = S.Data;
					C->SetAnimationMode(S.Mode);
				}
				C->TickAnimation(0.0f, false);
				if (!IsValid(C)) return;
				C->RefreshBoneTransforms(nullptr);
				if (!IsValid(C)) return;
				FinalizeBoneTransformsAndRefreshFollowers(C, true);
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
				if (bScrubGarmentDirect) RestoreSnap(WeakGarmSkel.Get(), PrevGarmSnap);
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
				CompanionFaceSync.SyncPoseFromBody(true);
				if (USkinnedMeshComponent* GR = WeakGarmSkinned.Get(); IsValid(GR)) ResetClothSimulationAfterPoseRestore(GR);
				if (USkinnedMeshComponent* BR = WeakBodySkinned.Get(); IsValid(BR) && BR != WeakGarmSkinned.Get()) ResetClothSimulationAfterPoseRestore(BR);
			}
			if (UWorld* W = WeakWorld.Get(); IsValid(W)) W->SendAllEndOfFrameUpdates();
		};

		auto InitScrub = [&](USkeletalMeshComponent* C)
		{
			if (!IsValid(C)) return;
			C->SetAnimationMode(EAnimationMode::AnimationSingleNode);
			if (C->GetSingleNodeInstance() == nullptr) C->InitAnim(true);
			C->SetAnimation(LeanTaskAnimation);
			C->Stop();
		};
		InitScrub(AnimDriver);
		if (bScrubGarmentDirect) InitScrub(GarmentSkel);

		const float ClipLen = FMath::Max(LeanTaskAnimation->GetPlayLength(), 0.05f);
		const float SafeRateScale = GetSafeAnimRateScale(LeanTaskAnimation);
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
					FinalizeBoneTransformsAndRefreshFollowers(D, false);
				}
				for (const TWeakObjectPtr<USkeletalMeshComponent>& WeakIC : WeakInterms)
				{
					if (USkeletalMeshComponent* IC = WeakIC.Get(); IsValid(IC) && IC->IsRegistered())
					{
						IC->TickAnimation(Dt, false);
						if (!WeakIC.IsValid()) return;
						IC->RefreshBoneTransforms(nullptr);
						if (!WeakIC.IsValid()) return;
						FinalizeBoneTransformsAndRefreshFollowers(IC, false);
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
				FinalizeBoneTransformsAndRefreshFollowers(B, true);
				if (!WeakBodySkel.IsValid()) return;
				CompanionFaceSync.SyncPoseFromBody(true);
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
					else B2->MarkRenderDynamicDataDirty();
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
					FinalizeBoneTransformsAndRefreshFollowers(G, true);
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
					else G2->MarkRenderDynamicDataDirty();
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

		// Clean t = 0 pose + cloth reset before upright gravity settle warmup
		StepSubstep(0.0f, SubDt);
		if (USkinnedMeshComponent* GR = WeakGarmSkinned.Get(); IsValid(GR)) ResetClothSimulationAfterPoseRestore(GR, SubDt);
		if (USkinnedMeshComponent* BR = WeakBodySkinned.Get(); IsValid(BR) && BR != WeakGarmSkinned.Get()) ResetClothSimulationAfterPoseRestore(BR, SubDt);
		const int32 WarmSteps = FMath::Clamp(FMath::RoundToInt32(FMath::Max(Config.InitialSettleSec, 0.0f) * SafeHz), 1, 240);
		for (int32 w = 0; w < WarmSteps; ++w) StepSubstep(0.0f, SubDt);

		TArray<FOpenNecklineCheckpointSample> Checkpoints;
		Checkpoints.Reserve(NumCheckpoints);
		TArray<FOpticsVertexOffender> AllOffenders;

		TArray<int32> OrderedRimVerts;
		TArray<TPair<int32, int32>> AnteriorRimEdges;
		TArray<int32> AnteriorRimVerts;
		TArray<int32> ShoulderSaddleVerts;
		TArray<float> BaseAnteriorRimStandoffsCm;
		TArray<float> BaseRimCornerBendDeg;
		FVector BaselineLeftAxis = FVector::ForwardVector;
		TArray<FVector> PrevRimTorsoLocalPos;
		TBitArray<> PrevRimTorsoLocalValid;
		TArray<FVector> PrevRimGpuOffsetLocal;
		TBitArray<> PrevRimGpuOffsetValid;

		// ~30 Hz fine-granularity CPU-to-CPU anterior neckline rim snap sampler (invariant to CheckpointCount and ClipLen!)
		const int32 SnapSampleStride = FMath::Max(1, FMath::RoundToInt32(SafeHz / 30.0f));
		auto SampleFineRimSnap = [&](const FActualGpuMeshReadbackData& CurCpuGarmGeo, const FIntrinsicCharacterFrame& CurFrame, float& InOutIntervalMaxSnapMm, int32& InOutWorstSnapVert)
		{
			if (AnteriorRimVerts.IsEmpty()) return;
			const FVector FOrig = CurFrame.Origin;
			const FVector FL = CurFrame.LeftAxis.GetSafeNormal();
			const FVector FF = CurFrame.FwdAxis.GetSafeNormal();
			const FVector FU = CurFrame.UpAxis.GetSafeNormal();
			for (int32 ai = 0; ai < AnteriorRimVerts.Num(); ++ai)
			{
				const int32 gv = AnteriorRimVerts[ai];
				if (!CurCpuGarmGeo.WorldPositions.IsValidIndex(gv)) continue;
				const FVector Rel = CurCpuGarmGeo.WorldPositions[gv] - FOrig;
				const FVector LocalP(FVector::DotProduct(Rel, FL), FVector::DotProduct(Rel, FF), FVector::DotProduct(Rel, FU));
				if (PrevRimTorsoLocalValid.IsValidIndex(ai) && PrevRimTorsoLocalValid[ai])
				{
					const float StepJumpMm = static_cast<float>(FVector::Distance(LocalP, PrevRimTorsoLocalPos[ai]) * 10.0);
					if (StepJumpMm > InOutIntervalMaxSnapMm)
					{
						InOutIntervalMaxSnapMm = StepJumpMm;
						InOutWorstSnapVert = gv;
					}
				}
				if (PrevRimTorsoLocalPos.IsValidIndex(ai))
				{
					PrevRimTorsoLocalPos[ai] = LocalP;
					PrevRimTorsoLocalValid[ai] = true;
				}
			}
		};

		TArray<FVector> VizUprightBody, VizUprightRim, VizLeanBody, VizLeanRim;
		FVector VizLeanLeftApex = FVector::ZeroVector, VizLeanRightApex = FVector::ZeroVector;
		FVector VizFwdAxis = FVector::RightVector, VizLeftAxis = FVector::ForwardVector, VizUpAxis = FVector::UpVector;
		float VizBestLeanPitch = -1.0f;

		float CurAnimT = 0.0f;
		for (int32 cp = 0; cp < NumCheckpoints; ++cp)
		{
			const float TargetT = (NumCheckpoints > 1) ? (ClipLen * static_cast<float>(cp) / static_cast<float>(NumCheckpoints - 1)) : 0.0f;
			float IntervalMaxRimSnapMm = 0.0f;
			int32 IntervalWorstSnapVert = INDEX_NONE;
			if (cp > 0 && TargetT > CurAnimT)
			{
				const float SpanAnim = TargetT - CurAnimT;
				const float WallSpanSec = SpanAnim / SafeRateScale;
				const int32 Steps = FMath::Clamp(FMath::CeilToInt(FMath::Min(WallSpanSec * SafeHz, 24000.0f)), 1, 24000);
				const float StepWallDt = WallSpanSec / static_cast<float>(Steps);
				for (int32 s = 1; s <= Steps; ++s)
				{
					const float SubT = CurAnimT + SpanAnim * (static_cast<float>(s) / static_cast<float>(Steps));
					StepSubstep(SubT, StepWallDt);
					if (!WeakBodySkinned.IsValid() || !WeakGarmSkinned.IsValid()) break;
					if (s < Steps && (s % SnapSampleStride == 0) && AnteriorRimVerts.Num() > 0)
					{
						FActualGpuMeshReadbackData MidGarm;
						if (ExtractActualWorldGeometryForPrimitive(WeakGarmSkinned.Get(), MidGarm) && WeakBodySkinned.IsValid())
						{
							const FIntrinsicCharacterFrame MidFrame = DeriveIntrinsicCharacterFrame(WeakBodySkinned.Get(), true);
							SampleFineRimSnap(MidGarm, MidFrame, IntervalMaxRimSnapMm, IntervalWorstSnapVert);
						}
					}
				}
				CurAnimT = TargetT;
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
			bool bGotB = false, bGotG = false;
			if (bHardwareRhi && Config.bUseGpuVramReadback)
			{
				const FActualGpuMeshReadbackData* BPtr = nullptr;
				const FActualGpuMeshReadbackData* GPtr = nullptr;
				if (DispatchAndReadBodyBeforeGarmentGpuGeometry(Session, WeakBodySkinned.Get(), WeakGarmSkinned.Get(), WeakFace.Get(), BPtr, GPtr, nullptr, true) &&
					BPtr && GPtr && BPtr->WorldPositions.Num() > 0 && GPtr->WorldPositions.Num() > 0)
				{
					BodyGeo = *BPtr;
					GarmGeo = *GPtr;
					bGotB = true;
					bGotG = true;
					if (GPtr->bReadFromGpuVram) Report.bUsedGpuVramCheckpoints = true;
				}
			}
			if (!WeakBodySkinned.IsValid() || !WeakGarmSkinned.IsValid()) break;
			if (!bGotB) bGotB = ExtractActualWorldGeometryForPrimitive(WeakBodySkinned.Get(), BodyGeo);
			if (!bGotG) bGotG = ExtractActualWorldGeometryForPrimitive(WeakGarmSkinned.Get(), GarmGeo);
			if (!bGotB || !bGotG || BodyGeo.WorldPositions.Num() < 8 || GarmGeo.WorldPositions.Num() < 8)
			{
				if (cp == 0) return FailWith(TEXT("OPEN_NECKLINE_UNREADABLE_GEOMETRY"), TEXT("Could not read valid Body and Garment geometry at baseline."));
				continue;
			}

			const FIntrinsicCharacterFrame CurFrame = DeriveIntrinsicCharacterFrame(WeakBodySkinned.Get(), true);
			const FVector TorsoOrigin = CurFrame.Origin;
			const FVector TorsoUp = CurFrame.UpAxis.GetSafeNormal();
			const FVector TorsoLeft = CurFrame.LeftAxis.GetSafeNormal();
			const FVector TorsoFwd = CurFrame.FwdAxis.GetSafeNormal();
			const bool bUseBodyMask = BodyGeo.bVerticesInRenderOrder && (BodyArmHeadVertMask.Num() == BodyGeo.WorldPositions.Num());
			const bool bUseGarmMask = GarmGeo.bVerticesInRenderOrder && (GarmArmHeadVertMask.Num() == GarmGeo.WorldPositions.Num());

			// Project body vertices to torso-local (Lat, Fwd, Elev) and find live Left/Right SBP breast apices
			double BodyMinElev = DBL_MAX, BodyMaxElev = -DBL_MAX, TorsoHalfLat = 12.0;
			FAnatomicalBustRegion BustReg;
			ResolveAnatomicalBustRegion(WeakBodySkinned.Get(), BodyGeo, nullptr, CurFrame, BustReg);
			for (int32 bv = 0; bv < BodyGeo.WorldPositions.Num(); ++bv)
			{
				if (BodyGeo.ValidSectionVertexMask.IsValidIndex(bv) && !BodyGeo.ValidSectionVertexMask[bv]) continue;
				if (bUseBodyMask && BodyArmHeadVertMask[bv]) continue;
				const FVector Rel = BodyGeo.WorldPositions[bv] - TorsoOrigin;
				const double E = FVector::DotProduct(Rel, TorsoUp);
				BodyMinElev = FMath::Min(BodyMinElev, E);
				BodyMaxElev = FMath::Max(BodyMaxElev, E);
			}
			const double BodySpan = FMath::Max(BodyMaxElev - BodyMinElev, 20.0);
			const double BustBandLo = (BustReg.bValid && BustReg.bDerivedFromSkeleton) ? BustReg.BustBandMinUp : (BodyMinElev + 0.56 * BodySpan);
			const double BustBandHi = (BustReg.bValid && BustReg.bDerivedFromSkeleton) ? BustReg.BustBandMaxUp : (BodyMinElev + 0.84 * BodySpan);
			if (BustReg.bValid && BustReg.TorsoHalfWidthCm > 6.0) TorsoHalfLat = BustReg.TorsoHalfWidthCm;

			FVector LeftApexW = TorsoOrigin + TorsoUp * (0.5 * (BustBandLo + BustBandHi)) + TorsoLeft * 7.5 + TorsoFwd * 10.0;
			FVector RightApexW = TorsoOrigin + TorsoUp * (0.5 * (BustBandLo + BustBandHi)) - TorsoLeft * 7.5 + TorsoFwd * 10.0;
			double BestLFwd = -DBL_MAX, BestRFwd = -DBL_MAX;
			double ChestMidFwd = 0.0;
			double ChestMinFwd = DBL_MAX, ChestMaxFwd = -DBL_MAX;
			TArray<FVector> UpperBodyPts;
			UpperBodyPts.Reserve(BodyGeo.WorldPositions.Num() / 3);
			for (int32 bv = 0; bv < BodyGeo.WorldPositions.Num(); ++bv)
			{
				if (BodyGeo.ValidSectionVertexMask.IsValidIndex(bv) && !BodyGeo.ValidSectionVertexMask[bv]) continue;
				if (bUseBodyMask && BodyArmHeadVertMask[bv]) continue;
				const FVector& WP = BodyGeo.WorldPositions[bv];
				if (WP.ContainsNaN()) continue;
				const FVector Rel = WP - TorsoOrigin;
				const double L = FVector::DotProduct(Rel, TorsoLeft);
				const double F = FVector::DotProduct(Rel, TorsoFwd);
				const double E = FVector::DotProduct(Rel, TorsoUp);
				if (E >= BustBandLo - 10.0 && E <= BustBandHi + 18.0)
				{
					UpperBodyPts.Add(WP);
				}
				if (E >= BustBandLo && E <= BustBandHi && FMath::Abs(L) <= TorsoHalfLat * 0.92)
				{
					ChestMinFwd = FMath::Min(ChestMinFwd, F);
					ChestMaxFwd = FMath::Max(ChestMaxFwd, F);
					if (L >= 2.0 && F > BestLFwd) { BestLFwd = F; LeftApexW = WP; }
					if (L <= -2.0 && F > BestRFwd) { BestRFwd = F; RightApexW = WP; }
				}
			}
			if (ChestMaxFwd > ChestMinFwd) ChestMidFwd = 0.5 * (ChestMinFwd + ChestMaxFwd);

			// At cp == 0: extract 1D open neckline border loop (or double-wall fold rim fallback) via 27-neighbor welding
			if (cp == 0)
			{
				BaselineLeftAxis = TorsoLeft;
				VizFwdAxis = TorsoFwd;
				VizLeftAxis = TorsoLeft;
				VizUpAxis = TorsoUp;

				const int32 NumG = GarmGeo.WorldPositions.Num();
				TArray<int32> GToW;
				TArray<FVector> WPts;
				TBitArray<> ValidMaskBits(true, NumG);
				if (GarmGeo.ValidSectionVertexMask.Num() == NumG)
				{
					for (int32 gv = 0; gv < NumG; ++gv) ValidMaskBits[gv] = GarmGeo.ValidSectionVertexMask[gv];
				}
				BuildWeldedVertexClusters27(GarmGeo.WorldPositions, &ValidMaskBits, 0.05, GToW, WPts);

				auto MakeEdgeK = [](int32 A, int32 B) -> uint64
				{
					return (static_cast<uint64>(static_cast<uint32>(FMath::Min(A, B))) << 32) | static_cast<uint32>(FMath::Max(A, B));
				};
				struct FEdgeInfo
				{
					int32 Count = 0;
					int32 OrigA = INDEX_NONE, OrigB = INDEX_NONE;
					FVector N0 = FVector::ZeroVector, N1 = FVector::ZeroVector;
				};
				TMap<uint64, FEdgeInfo> EdgeMap;
				for (int32 t = 0; t + 2 < GarmGeo.Indices.Num(); t += 3)
				{
					const int32 I0 = static_cast<int32>(GarmGeo.Indices[t]);
					const int32 I1 = static_cast<int32>(GarmGeo.Indices[t + 1]);
					const int32 I2 = static_cast<int32>(GarmGeo.Indices[t + 2]);
					if (!GToW.IsValidIndex(I0) || !GToW.IsValidIndex(I1) || !GToW.IsValidIndex(I2)) continue;
					const int32 W0 = GToW[I0], W1 = GToW[I1], W2 = GToW[I2];
					if (W0 == INDEX_NONE || W1 == INDEX_NONE || W2 == INDEX_NONE || W0 == W1 || W1 == W2 || W2 == W0) continue;
					const FVector FN = FVector::CrossProduct(GarmGeo.WorldPositions[I2] - GarmGeo.WorldPositions[I0], GarmGeo.WorldPositions[I1] - GarmGeo.WorldPositions[I0]).GetSafeNormal();
					const int32 OT[3] = { I0, I1, I2 };
					const int32 WT[3] = { W0, W1, W2 };
					for (int32 e = 0; e < 3; ++e)
					{
						const int32 W0e = WT[e];
						const int32 W1e = WT[(e + 1) % 3];
						const int32 O0e = OT[e];
						const int32 O1e = OT[(e + 1) % 3];
						const uint64 EK = MakeEdgeK(W0e, W1e);
						FEdgeInfo& EI = EdgeMap.FindOrAdd(EK);
						// Canonicalize OrigA -> Min(W0e, W1e) and OrigB -> Max(W0e, W1e) to match WA/WB in MakeEdgeK!
						if (EI.Count == 0)
						{
							EI.OrigA = (W0e <= W1e) ? O0e : O1e;
							EI.OrigB = (W0e <= W1e) ? O1e : O0e;
							EI.N0 = FN;
						}
						else if (EI.Count == 1) { EI.N1 = FN; }
						++EI.Count;
					}
				}

				const double NeckBandMinElev = BustBandLo - 6.0;
				const double NeckBandMaxLat = FMath::Max(TorsoHalfLat * 1.05, 16.0);
				auto CollectRimEdges = [&](bool bDoubleWallFoldFallback, TArray<TPair<int32, int32>>& OutWEdges, TMap<int32, int32>& OutWToOrig)
				{
					OutWEdges.Reset();
					OutWToOrig.Reset();
					for (const TPair<uint64, FEdgeInfo>& KV : EdgeMap)
					{
						const FEdgeInfo& EI = KV.Value;
						const bool bMatch = bDoubleWallFoldFallback
							? (EI.Count == 2 && !EI.N0.IsNearlyZero() && !EI.N1.IsNearlyZero() && FVector::DotProduct(EI.N0, EI.N1) <= -0.65)
							: (EI.Count == 1);
						if (!bMatch) continue;
						if (bUseGarmMask && (GarmArmHeadVertMask[EI.OrigA] || GarmArmHeadVertMask[EI.OrigB])) continue;
						const int32 WA = static_cast<int32>(KV.Key >> 32);
						const int32 WB = static_cast<int32>(KV.Key & 0xFFFFFFFFu);
						const FVector Mid = 0.5 * (WPts[WA] + WPts[WB]) - TorsoOrigin;
						const double E = FVector::DotProduct(Mid, TorsoUp);
						const double L = FMath::Abs(FVector::DotProduct(Mid, TorsoLeft));
						if (E < NeckBandMinElev || L > NeckBandMaxLat) continue;
						OutWEdges.Add(TPair<int32, int32>(WA, WB));
						OutWToOrig.FindOrAdd(WA) = EI.OrigA;
						OutWToOrig.FindOrAdd(WB) = EI.OrigB;
					}
				};
				TArray<TPair<int32, int32>> CandWEdges;
				TMap<int32, int32> WToOrig;
				CollectRimEdges(false, CandWEdges, WToOrig);
				if (CandWEdges.Num() < 4)
				{
					CollectRimEdges(true, CandWEdges, WToOrig);
				}

				// Trace connected 1D rim components and pick the highest medial neckline loop
				TMap<int32, TArray<int32, TInlineAllocator<4>>> RimAdj;
				for (const TPair<int32, int32>& E : CandWEdges)
				{
					RimAdj.FindOrAdd(E.Key).AddUnique(E.Value);
					RimAdj.FindOrAdd(E.Value).AddUnique(E.Key);
				}
				TSet<int32> VisitedW;
				TArray<int32> BestChainW;
				double BestChainScore = -DBL_MAX;
				for (const auto& KV : RimAdj)
				{
					if (VisitedW.Contains(KV.Key)) continue;
					TArray<int32> CompW;
					TArray<int32> Q;
					Q.Add(KV.Key);
					VisitedW.Add(KV.Key);
					for (int32 qi = 0; qi < Q.Num(); ++qi)
					{
						const int32 Cur = Q[qi];
						CompW.Add(Cur);
						if (const auto* Nbs = RimAdj.Find(Cur))
						{
							for (int32 Nb : *Nbs)
							{
								if (!VisitedW.Contains(Nb)) { VisitedW.Add(Nb); Q.Add(Nb); }
							}
						}
					}
					if (CompW.Num() < 4) continue;
					double MinL = DBL_MAX, MaxL = -DBL_MAX, SumElev = 0.0, MaxFwd = -DBL_MAX;
					for (int32 w : CompW)
					{
						const FVector Rel = WPts[w] - TorsoOrigin;
						const double L = FVector::DotProduct(Rel, TorsoLeft);
						MinL = FMath::Min(MinL, L);
						MaxL = FMath::Max(MaxL, L);
						SumElev += FVector::DotProduct(Rel, TorsoUp);
						MaxFwd = FMath::Max(MaxFwd, FVector::DotProduct(Rel, TorsoFwd));
					}
					const bool bSpansMid = (MinL <= 3.5 && MaxL >= -3.5);
					const double MeanElev = SumElev / static_cast<double>(CompW.Num());
					const double Score = (bSpansMid ? 10000.0 : -5000.0) + MeanElev * 20.0 + static_cast<double>(CompW.Num()) * 2.0 + MaxFwd;
					if (Score > BestChainScore)
					{
						BestChainScore = Score;
						BestChainW = MoveTemp(CompW);
					}
				}
				if (BestChainW.Num() < 4)
				{
					return FailWith(TEXT("OPEN_NECKLINE_NO_RIM_LOOP_FOUND"), TEXT("Could not locate an open or folded 1D neckline rim loop in the upper-chest band."));
				}

				// Order BestChainW along connected rim edges so consecutive vertices form 1D border segments
				TSet<int32> CompSet(BestChainW);
				int32 StartW = BestChainW[0];
				for (int32 w : BestChainW)
				{
					if (const auto* Nbs = RimAdj.Find(w); Nbs && Nbs->Num() == 1) { StartW = w; break; }
				}
				TArray<int32> OrderedW;
				OrderedW.Reserve(BestChainW.Num());
				TSet<int32> Walked;
				int32 CurW = StartW;
				while (CurW != INDEX_NONE && !Walked.Contains(CurW))
				{
					Walked.Add(CurW);
					OrderedW.Add(CurW);
					int32 NextW = INDEX_NONE;
					if (const auto* Nbs = RimAdj.Find(CurW))
					{
						for (int32 Nb : *Nbs)
						{
							if (CompSet.Contains(Nb) && !Walked.Contains(Nb)) { NextW = Nb; break; }
						}
					}
					CurW = NextW;
				}
				double RimTopElev = -DBL_MAX, RimHalfSpanLat = 4.0;
				for (int32 w : OrderedW)
				{
					if (const int32* OrigPtr = WToOrig.Find(w); OrigPtr && GarmGeo.WorldPositions.IsValidIndex(*OrigPtr))
					{
						OrderedRimVerts.Add(*OrigPtr);
						const FVector Rel = GarmGeo.WorldPositions[*OrigPtr] - TorsoOrigin;
						RimTopElev = FMath::Max(RimTopElev, FVector::DotProduct(Rel, TorsoUp));
						RimHalfSpanLat = FMath::Max(RimHalfSpanLat, FMath::Abs(FVector::DotProduct(Rel, TorsoLeft)));
					}
				}
				if (OrderedRimVerts.Num() < 4)
				{
					return FailWith(TEXT("OPEN_NECKLINE_NO_RIM_LOOP_FOUND"), TEXT("Ordered neckline rim had fewer than 4 valid vertices."));
				}

				// Split 1D neckline rim into Shoulder Saddles (anchored) vs Free Anterior Neckline Rim (allowed to gape!)
				TBitArray<> IsAnteriorRim(false, OrderedRimVerts.Num());
				for (int32 ri = 0; ri < OrderedRimVerts.Num(); ++ri)
				{
					const int32 gv = OrderedRimVerts[ri];
					const FVector Rel = GarmGeo.WorldPositions[gv] - TorsoOrigin;
					const double E = FVector::DotProduct(Rel, TorsoUp);
					const double L = FMath::Abs(FVector::DotProduct(Rel, TorsoLeft));
					const double F = FVector::DotProduct(Rel, TorsoFwd);
					if (E >= RimTopElev - 4.5 && L >= RimHalfSpanLat * 0.42)
					{
						ShoulderSaddleVerts.Add(gv);
					}
					if (F >= ChestMidFwd && L <= RimHalfSpanLat * 0.85)
					{
						AnteriorRimVerts.Add(gv);
						IsAnteriorRim[ri] = true;
					}
				}
				if (AnteriorRimVerts.IsEmpty())
				{
					// Fallback: all anterior-most half of ordered rim vertices
					for (int32 ri = 0; ri < OrderedRimVerts.Num(); ++ri)
					{
						const int32 gv = OrderedRimVerts[ri];
						if (FVector::DotProduct(GarmGeo.WorldPositions[gv] - TorsoOrigin, TorsoFwd) >= ChestMidFwd - 2.0)
						{
							AnteriorRimVerts.Add(gv);
							IsAnteriorRim[ri] = true;
						}
					}
				}
				for (int32 ri = 0; ri < OrderedRimVerts.Num(); ++ri)
				{
					const int32 NextRi = (ri + 1) % OrderedRimVerts.Num();
					if (NextRi == 0 && FVector::DistSquared(GarmGeo.WorldPositions[OrderedRimVerts[ri]], GarmGeo.WorldPositions[OrderedRimVerts[0]]) > 8.0 * 8.0)
					{
						continue;
					}
					if (IsAnteriorRim[ri] || IsAnteriorRim[NextRi])
					{
						AnteriorRimEdges.Add(TPair<int32, int32>(OrderedRimVerts[ri], OrderedRimVerts[NextRi]));
					}
				}

				Report.DetectedNecklineRimVertexCount = OrderedRimVerts.Num();
				Report.AnteriorRimVertexCount = AnteriorRimVerts.Num();
				Report.ShoulderSaddleVertexCount = ShoulderSaddleVerts.Num();

			} // end cp == 0 neckline rim extraction

			// Build exact torso-only body triangle spatial grid ONCE per checkpoint for exact nearest-surface
			// distances (zero strided subsampling gap floor on MetaHumans!) AND 1D edge-vs-triangle pierce tests!
			FActualGpuMeshReadbackData TorsoBodyGeo;
			TorsoBodyGeo.WorldPositions = BodyGeo.WorldPositions;
			TorsoBodyGeo.WorldNormals = BodyGeo.WorldNormals;
			TorsoBodyGeo.Indices = BodyGeo.Indices;
			TorsoBodyGeo.ValidSectionVertexMask.Init(true, BodyGeo.WorldPositions.Num());
			for (int32 bv = 0; bv < BodyGeo.WorldPositions.Num(); ++bv)
			{
				const bool bValidSec = !BodyGeo.ValidSectionVertexMask.IsValidIndex(bv) || BodyGeo.ValidSectionVertexMask[bv];
				const bool bNotArmHead = !(bUseBodyMask && BodyArmHeadVertMask[bv]);
				TorsoBodyGeo.ValidSectionVertexMask[bv] = bValidSec && bNotArmHead;
			}
			ExtremePoseInternal::FSimpleTriGrid BodyGrid;
			BodyGrid.Build(TorsoBodyGeo, TorsoOrigin, 3.5);
			FIntVector BodyGridCellMin(INT32_MAX, INT32_MAX, INT32_MAX);
			FIntVector BodyGridCellMax(INT32_MIN, INT32_MIN, INT32_MIN);
			for (const auto& CellKV : BodyGrid.Cells)
			{
				BodyGridCellMin = BodyGridCellMin.ComponentMin(CellKV.Key);
				BodyGridCellMax = BodyGridCellMax.ComponentMax(CellKV.Key);
			}
			auto QueryExactBodySurfaceDistCm = [&](const FVector& PtW) -> float
			{
				double BestD2 = DBL_MAX;
				const FVector RelC = PtW - TorsoOrigin;
				const FIntVector C(FMath::FloorToInt(RelC.X / BodyGrid.CellSizeCm), FMath::FloorToInt(RelC.Y / BodyGrid.CellSizeCm), FMath::FloorToInt(RelC.Z / BodyGrid.CellSizeCm));
				// Expand shell-by-shell (Rad = 1..3), terminating early ONLY once BestD2 is provably within the searched
				// shell radius (Rad * CellSizeCm) so a far corner hit in Rad=1 never skips a closer triangle in Rad=2!
				for (int32 Rad = 1; Rad <= 3; ++Rad)
				{
					for (int32 dz = -Rad; dz <= Rad; ++dz)
					{
						for (int32 dy = -Rad; dy <= Rad; ++dy)
						{
							for (int32 dx = -Rad; dx <= Rad; ++dx)
							{
								if (Rad > 1 && FMath::Abs(dx) < Rad && FMath::Abs(dy) < Rad && FMath::Abs(dz) < Rad) continue;
								if (const auto* Bucket = BodyGrid.Cells.Find(C + FIntVector(dx, dy, dz)))
								{
									for (int32 TIdx : *Bucket)
									{
										const ExtremePoseInternal::FSimpleTriGrid::FTri& T = BodyGrid.Tris[TIdx];
										const FVector Closest = FMath::ClosestPointOnTriangleToPoint(PtW, T.P0, T.P1, T.P2);
										BestD2 = FMath::Min(BestD2, FVector::DistSquared(PtW, Closest));
									}
								}
							}
						}
					}
					const double ShellMinDist = static_cast<double>(Rad) * BodyGrid.CellSizeCm;
					if (BestD2 <= ShellMinDist * ShellMinDist)
					{
						break;
					}
				}
				const double MaxGridBoundSq = FMath::Square(3.0 * BodyGrid.CellSizeCm);
				if (BestD2 > MaxGridBoundSq)
				{
					for (int32 bi = 0; bi < UpperBodyPts.Num(); ++bi)
					{
						BestD2 = FMath::Min(BestD2, FVector::DistSquared(PtW, UpperBodyPts[bi]));
					}
				}
				return (BestD2 < DBL_MAX * 0.5) ? static_cast<float>(FMath::Sqrt(BestD2)) : -1.0f;
			};

			if (cp == 0)
			{
				// Record exact per-vertex upright baseline anterior rim standoff from body surface
				// (using paired per-vertex deltas eliminates cleavage-valley P75-P50 bias on frozen/pinned garments!)
				BaseAnteriorRimStandoffsCm.SetNum(AnteriorRimVerts.Num());
				for (int32 ai = 0; ai < AnteriorRimVerts.Num(); ++ai)
				{
					const int32 gv = AnteriorRimVerts[ai];
					const float D = GarmGeo.WorldPositions.IsValidIndex(gv) ? QueryExactBodySurfaceDistCm(GarmGeo.WorldPositions[gv]) : 0.0f;
					BaseAnteriorRimStandoffsCm[ai] = FMath::Max(0.0f, D);
				}

				VizUprightBody = UpperBodyPts;
				VizUprightRim.Reserve(OrderedRimVerts.Num());
				for (int32 gv : OrderedRimVerts)
				{
					if (GarmGeo.WorldPositions.IsValidIndex(gv)) VizUprightRim.Add(GarmGeo.WorldPositions[gv]);
				}
				PrevRimTorsoLocalPos.Init(FVector::ZeroVector, AnteriorRimVerts.Num());
				PrevRimTorsoLocalValid.Init(false, AnteriorRimVerts.Num());
				PrevRimGpuOffsetLocal.Init(FVector::ZeroVector, AnteriorRimVerts.Num());
				PrevRimGpuOffsetValid.Init(false, AnteriorRimVerts.Num());

				// Record upright rest-pose bend angle at every anterior neckline corner so authored square-neck,
				// V-neck, or coarse quad-grid corners NEVER false-fire dynamic apex V-hook snag alerts!
				const int32 NumInitEdges = AnteriorRimEdges.Num();
				BaseRimCornerBendDeg.Init(0.0f, NumInitEdges);
				for (int32 ei = 0; ei < NumInitEdges; ++ei)
				{
					const int32 NextEi = (ei + 1) % NumInitEdges;
					if (NextEi == 0 && NumInitEdges < 3) continue;
					const int32 VA = AnteriorRimEdges[ei].Key;
					const int32 VB = AnteriorRimEdges[ei].Value;
					const int32 VC = AnteriorRimEdges[NextEi].Value;
					if (AnteriorRimEdges[NextEi].Key != VB || VA == VC) continue;
					if (!GarmGeo.WorldPositions.IsValidIndex(VA) || !GarmGeo.WorldPositions.IsValidIndex(VB) || !GarmGeo.WorldPositions.IsValidIndex(VC)) continue;
					const FVector D0 = (GarmGeo.WorldPositions[VB] - GarmGeo.WorldPositions[VA]).GetSafeNormal();
					const FVector D1 = (GarmGeo.WorldPositions[VC] - GarmGeo.WorldPositions[VB]).GetSafeNormal();
					if (!D0.IsNearlyZero() && !D1.IsNearlyZero())
					{
						BaseRimCornerBendDeg[ei] = ExtremePoseInternal::AngleDegBetween(D0, D1);
					}
				}
			}

			// Compute checkpoint metrics
			FOpenNecklineCheckpointSample Samp;
			Samp.TimeSec = TargetT;
			// Measure BOTH full pelvis->neck torso pitch AND upper-chest (spine_04/spine_03 -> neck_01) pitch
			// so curved-spine kitchen-sink / dishwashing forward leans register true upper-chest gravity pitch!
			FVector EffectiveChestUp = TorsoUp;
			float EffectivePitchDeg = ExtremePoseInternal::AngleDegBetween(TorsoUp, FVector::UpVector);
			if (USkeletalMeshComponent* BSkel = WeakBodySkel.Get(); IsValid(BSkel) &&
				Bones.SpineMid != INDEX_NONE && Bones.Neck != INDEX_NONE &&
				Bones.SpineMid < BSkel->GetNumComponentSpaceTransforms() && Bones.Neck < BSkel->GetNumComponentSpaceTransforms())
			{
				const FTransform CompXf = BSkel->GetComponentTransform();
				const FVector PSpine = BSkel->GetBoneTransform(Bones.SpineMid, CompXf).GetLocation();
				const FVector PNeck = BSkel->GetBoneTransform(Bones.Neck, CompXf).GetLocation();
				const FVector UpperVec = PNeck - PSpine;
				if (UpperVec.SizeSquared() >= 25.0)
				{
					const FVector UpperDir = UpperVec.GetSafeNormal();
					const float UpperPitchDeg = ExtremePoseInternal::AngleDegBetween(UpperDir, FVector::UpVector);
					if (UpperPitchDeg > EffectivePitchDeg)
					{
						EffectivePitchDeg = UpperPitchDeg;
						EffectiveChestUp = UpperDir;
					}
				}
			}
			// Derive upper-chest anterior normal perpendicular to EffectiveChestUp & TorsoLeft for forward-facing check
			const FVector EffectiveChestFwd = FVector::CrossProduct(TorsoLeft, EffectiveChestUp).GetSafeNormal();
			const FVector CheckFwd = (!EffectiveChestFwd.IsNearlyZero() && FVector::DotProduct(EffectiveChestFwd, TorsoFwd) > 0.0)
				? EffectiveChestFwd
				: (!EffectiveChestFwd.IsNearlyZero() ? -EffectiveChestFwd : TorsoFwd);
			Samp.TorsoPitchFromUpDeg = EffectivePitchDeg;
			Samp.bTorsoFacingDown = (FVector::DotProduct(CheckFwd, -FVector::UpVector) > 0.25);
			{
				// Torso axial twist relative to upright baseline LeftAxis projected onto horizontal plane
				const FVector BaseLH = FVector(BaselineLeftAxis.X, BaselineLeftAxis.Y, 0.0).GetSafeNormal();
				const FVector CurLH = FVector(TorsoLeft.X, TorsoLeft.Y, 0.0).GetSafeNormal();
				Samp.TorsoAxialTwistDeg = (!BaseLH.IsNearlyZero() && !CurLH.IsNearlyZero())
					? ExtremePoseInternal::AngleDegBetween(BaseLH, CurLH)
					: 0.0f;
			}

			// 1. Shoulder-saddle P90 clearance (mm) using exact body triangle distance
			if (ShoulderSaddleVerts.Num() > 0 && BodyGrid.Tris.Num() > 0)
			{
				TArray<float> ShDistsMm;
				ShDistsMm.Reserve(ShoulderSaddleVerts.Num());
				float WorstShDistMm = -1.0f;
				int32 WorstShVert = INDEX_NONE;
				for (int32 gv : ShoulderSaddleVerts)
				{
					if (!GarmGeo.WorldPositions.IsValidIndex(gv)) continue;
					const float DistCm = QueryExactBodySurfaceDistCm(GarmGeo.WorldPositions[gv]);
					if (DistCm >= 0.0f)
					{
						const float DistMm = DistCm * 10.0f;
						ShDistsMm.Add(DistMm);
						if (DistMm > WorstShDistMm) { WorstShDistMm = DistMm; WorstShVert = gv; }
					}
				}
				if (ShDistsMm.Num() > 0)
				{
					ShDistsMm.Sort();
					Samp.ShoulderSaddleGapP90Mm = ShDistsMm[FMath::Clamp(FMath::FloorToInt(0.90f * (ShDistsMm.Num() - 1)), 0, ShDistsMm.Num() - 1)];
					if (Config.MaxAllowedShoulderSaddleGapMm > 0.0f && Samp.ShoulderSaddleGapP90Mm > Config.MaxAllowedShoulderSaddleGapMm)
					{
						FOpticsVertexOffender Off;
						Off.VertexIndex = WorstShVert;
						Off.FrameIndex = cp;
						Off.IssueType = TEXT("SHOULDER_SADDLE_FLOAT");
						Off.RegionName = TEXT("ShoulderSaddle");
						if (GarmGeo.WorldPositions.IsValidIndex(WorstShVert)) Off.LocationCm = GarmGeo.WorldPositions[WorstShVert];
						Off.SeverityMm = Samp.ShoulderSaddleGapP90Mm;
						Off.SecondaryMetricMm = Config.MaxAllowedShoulderSaddleGapMm;
						Off.Detail = FString::Printf(TEXT("cp=%d(t=%.2fs) ShoulderSaddleGapP90=%.1fmm > %.1fmm"), cp, TargetT, Samp.ShoulderSaddleGapP90Mm, Config.MaxAllowedShoulderSaddleGapMm);
						PushBoundedOpticsOffender(AllOffenders, MoveTemp(Off), 24);
					}
				}
			}

			// 2. Free anterior neckline gape (mm via paired per-vertex deltas), strictly CPU-to-CPU fine-substep snap (mm)
			//    + separate checkpoint-to-checkpoint GPU deformer offset delta (prevents smooth steady-state GPU deformers
			//    from creating fake CPU-vs-GPU teleport snaps while still catching true GPU deformer teleport snaps!),
			//    and signed Rim-to-Apex margins (mm).
			{
				FActualGpuMeshReadbackData CpuSnapGarm;
				const bool bNeedCpuCopy = GarmGeo.bReadFromGpuVram && WeakGarmSkinned.IsValid() &&
					ExtractActualWorldGeometryForPrimitive(WeakGarmSkinned.Get(), CpuSnapGarm) &&
					CpuSnapGarm.WorldPositions.Num() == GarmGeo.WorldPositions.Num();
				const FActualGpuMeshReadbackData& SnapSource = bNeedCpuCopy ? CpuSnapGarm : GarmGeo;
				SampleFineRimSnap(SnapSource, CurFrame, IntervalMaxRimSnapMm, IntervalWorstSnapVert);

				// Track checkpoint-to-checkpoint change in (GPU - CPU) deformer offset so true GPU deformer snaps are caught
				// without ever penalizing a smooth steady-state GPU contact offset!
				if (bNeedCpuCopy)
				{
					for (int32 ai = 0; ai < AnteriorRimVerts.Num(); ++ai)
					{
						const int32 gv = AnteriorRimVerts[ai];
						if (!GarmGeo.WorldPositions.IsValidIndex(gv) || !CpuSnapGarm.WorldPositions.IsValidIndex(gv)) continue;
						const FVector DeltaW = GarmGeo.WorldPositions[gv] - CpuSnapGarm.WorldPositions[gv];
						const FVector GpuOffLocal(
							FVector::DotProduct(DeltaW, TorsoLeft),
							FVector::DotProduct(DeltaW, TorsoFwd),
							FVector::DotProduct(DeltaW, TorsoUp));
						if (cp > 0 && PrevRimGpuOffsetValid.IsValidIndex(ai) && PrevRimGpuOffsetValid[ai])
						{
							const float GpuDeltaSnapMm = static_cast<float>(FVector::Distance(GpuOffLocal, PrevRimGpuOffsetLocal[ai]) * 10.0);
							if (GpuDeltaSnapMm > IntervalMaxRimSnapMm)
							{
								IntervalMaxRimSnapMm = GpuDeltaSnapMm;
								IntervalWorstSnapVert = gv;
							}
						}
						if (PrevRimGpuOffsetLocal.IsValidIndex(ai))
						{
							PrevRimGpuOffsetLocal[ai] = GpuOffLocal;
							PrevRimGpuOffsetValid[ai] = true;
						}
					}
				}
			}
			Samp.RimSingleStepSnapMm = (cp > 0) ? IntervalMaxRimSnapMm : 0.0f;
			if (cp > 0 && Config.MaxAllowedRimSingleStepSnapMm > 0.0f && Samp.RimSingleStepSnapMm > Config.MaxAllowedRimSingleStepSnapMm && AnteriorRimVerts.Num() > 0)
			{
				const int32 SnapVert = GarmGeo.WorldPositions.IsValidIndex(IntervalWorstSnapVert) ? IntervalWorstSnapVert : AnteriorRimVerts[0];
				FOpticsVertexOffender Off;
				Off.VertexIndex = SnapVert;
				Off.FrameIndex = cp;
				Off.IssueType = TEXT("NECKLINE_RIM_SNAP");
				Off.RegionName = TEXT("AnteriorNecklineRim");
				if (GarmGeo.WorldPositions.IsValidIndex(SnapVert)) Off.LocationCm = GarmGeo.WorldPositions[SnapVert];
				Off.SeverityMm = Samp.RimSingleStepSnapMm;
				Off.SecondaryMetricMm = Config.MaxAllowedRimSingleStepSnapMm;
				Off.Detail = FString::Printf(TEXT("cp=%d(t=%.2fs) Neckline rim peak ~30Hz single-step jump=%.1fmm (> %.1fmm)"), cp, TargetT, Samp.RimSingleStepSnapMm, Config.MaxAllowedRimSingleStepSnapMm);
				PushBoundedOpticsOffender(AllOffenders, MoveTemp(Off), 24);
			}

			TArray<float> AntGapeDeltasMm;
			AntGapeDeltasMm.Reserve(AnteriorRimVerts.Num());
			const FVector LeftApexLocal(
				FVector::DotProduct(LeftApexW - TorsoOrigin, TorsoLeft),
				FVector::DotProduct(LeftApexW - TorsoOrigin, TorsoFwd),
				FVector::DotProduct(LeftApexW - TorsoOrigin, TorsoUp));
			const FVector RightApexLocal(
				FVector::DotProduct(RightApexW - TorsoOrigin, TorsoLeft),
				FVector::DotProduct(RightApexW - TorsoOrigin, TorsoFwd),
				FVector::DotProduct(RightApexW - TorsoOrigin, TorsoUp));

			double BestLeftMarginMm = 25.0;
			double BestRightMarginMm = 25.0;
			double BestLeftLatDistCm = DBL_MAX;
			double BestRightLatDistCm = DBL_MAX;
			bool bGotLeftMargin = false, bGotRightMargin = false;
			for (int32 ai = 0; ai < AnteriorRimVerts.Num(); ++ai)
			{
				const int32 gv = AnteriorRimVerts[ai];
				if (!GarmGeo.WorldPositions.IsValidIndex(gv)) continue;
				const FVector& GP = GarmGeo.WorldPositions[gv];
				const FVector Rel = GP - TorsoOrigin;
				const FVector LocalP(FVector::DotProduct(Rel, TorsoLeft), FVector::DotProduct(Rel, TorsoFwd), FVector::DotProduct(Rel, TorsoUp));

				// Paired per-vertex anterior standoff delta vs upright baseline (mm; zero cleavage-valley quantile bias!)
				const float CurDistCm = QueryExactBodySurfaceDistCm(GP);
				if (CurDistCm >= 0.0f && BaseAnteriorRimStandoffsCm.IsValidIndex(ai))
				{
					AntGapeDeltasMm.Add(FMath::Max(0.0f, (CurDistCm - BaseAnteriorRimStandoffsCm[ai]) * 10.0f));
				}

				// Signed Rim-to-Apex margin (mm): positive when rim sits superior/medial covering the apex; negative when slipped laterally/inferiorly past apex!
				if (LocalP.X >= 0.0)
				{
					const double LatDistCm = FMath::Abs(LocalP.X - LeftApexLocal.X);
					if (LatDistCm <= 10.0 && (!bGotLeftMargin || LatDistCm < BestLeftLatDistCm))
					{
						// Project rim offset relative to apex along the superior-medial cover vector (+Up + inward -Lat)
						BestLeftMarginMm = ((LocalP.Z - LeftApexLocal.Z) * 0.85 + (LeftApexLocal.X - LocalP.X) * 0.35) * 10.0;
						BestLeftLatDistCm = LatDistCm;
						bGotLeftMargin = true;
					}
				}
				if (LocalP.X <= 0.0)
				{
					const double LatDistCm = FMath::Abs(LocalP.X - RightApexLocal.X);
					if (LatDistCm <= 10.0 && (!bGotRightMargin || LatDistCm < BestRightLatDistCm))
					{
						BestRightMarginMm = ((LocalP.Z - RightApexLocal.Z) * 0.85 + (LocalP.X - RightApexLocal.X) * 0.35) * 10.0;
						BestRightLatDistCm = LatDistCm;
						bGotRightMargin = true;
					}
				}
			}
			if (AntGapeDeltasMm.Num() > 0)
			{
				AntGapeDeltasMm.Sort();
				Samp.AnteriorNecklineGapeMm = AntGapeDeltasMm[FMath::Clamp(FMath::FloorToInt(0.75f * (AntGapeDeltasMm.Num() - 1)), 0, AntGapeDeltasMm.Num() - 1)];
			}
			Samp.LeftRimToApexMarginMm = bGotLeftMargin ? static_cast<float>(BestLeftMarginMm) : 25.0f;
			Samp.RightRimToApexMarginMm = bGotRightMargin ? static_cast<float>(BestRightMarginMm) : 25.0f;
			Samp.bAnySideGrazingApex = (FMath::Abs(Samp.LeftRimToApexMarginMm) <= 12.0f || FMath::Abs(Samp.RightRimToApexMarginMm) <= 12.0f);
			Samp.bAnySideSlippedPastApex = (Samp.LeftRimToApexMarginMm < -12.0f || Samp.RightRimToApexMarginMm < -12.0f);

			// 3. 1D anterior neckline rim V-hook snag kink angle (deg) within 8 cm of either live breast apex
			//    (includes closed-loop wrap-around (Last -> 0) so a kink at vertex 0 is never missed!)
			const int32 NumAntEdges = AnteriorRimEdges.Num();
			for (int32 ei = 0; ei < NumAntEdges; ++ei)
			{
				const int32 NextEi = (ei + 1) % NumAntEdges;
				if (NextEi == 0 && NumAntEdges < 3) continue;
				const int32 VA = AnteriorRimEdges[ei].Key;
				const int32 VB = AnteriorRimEdges[ei].Value;
				const int32 VC = AnteriorRimEdges[NextEi].Value;
				if (AnteriorRimEdges[NextEi].Key != VB || VA == VC) continue;
				if (!GarmGeo.WorldPositions.IsValidIndex(VA) || !GarmGeo.WorldPositions.IsValidIndex(VB) || !GarmGeo.WorldPositions.IsValidIndex(VC)) continue;
				const FVector& PA = GarmGeo.WorldPositions[VA];
				const FVector& PB = GarmGeo.WorldPositions[VB];
				const FVector& PC = GarmGeo.WorldPositions[VC];
				const bool bNearApex = (FVector::DistSquared(PB, LeftApexW) <= 8.0 * 8.0) || (FVector::DistSquared(PB, RightApexW) <= 8.0 * 8.0);
				if (!bNearApex) continue;
				const FVector D0 = (PB - PA).GetSafeNormal();
				const FVector D1 = (PC - PB).GetSafeNormal();
				if (D0.IsNearlyZero() || D1.IsNearlyZero()) continue;
				const float RawKinkDeg = ExtremePoseInternal::AngleDegBetween(D0, D1);
				// Subtract authored rest-pose neckline bend angle so square-neck/V-neck corners never false-fire!
				const float BaseBendDeg = BaseRimCornerBendDeg.IsValidIndex(ei) ? BaseRimCornerBendDeg[ei] : 0.0f;
				const float KinkDeg = FMath::Max(0.0f, RawKinkDeg - BaseBendDeg);
				if (KinkDeg > Samp.RimApexSnagKinkDeg)
				{
					Samp.RimApexSnagKinkDeg = KinkDeg;
					if (Config.MaxAllowedRimSnagKinkDeg > 0.0f && KinkDeg > Config.MaxAllowedRimSnagKinkDeg)
					{
						FOpticsVertexOffender Off;
						Off.VertexIndex = VB;
						Off.FrameIndex = cp;
						Off.IssueType = TEXT("NECKLINE_RIM_VHOOK_SNAG");
						Off.RegionName = TEXT("ApexRim");
						Off.LocationCm = PB;
						Off.SeverityMm = KinkDeg;
						Off.SecondaryMetricMm = Config.MaxAllowedRimSnagKinkDeg;
						Off.Detail = FString::Printf(TEXT("cp=%d(t=%.2fs) Neckline rim V-hook kink=%.1fdeg > %.1fdeg near breast apex"), cp, TargetT, KinkDeg, Config.MaxAllowedRimSnagKinkDeg);
						PushBoundedOpticsOffender(AllOffenders, MoveTemp(Off), 24);
					}
				}
			}

			// 4. Exact 1D neckline border edge-segment vs live body breast/chest triangle pierce test
			//    Queries the segment AABB clamped to BodyGrid's populated cell bounds [BodyGridCellMin, BodyGridCellMax]
			//    so long chords > 7 cm never miss AND exploded cloth vertices can never freeze the editor!
			if (AnteriorRimEdges.Num() > 0 && BodyGrid.Tris.Num() > 0 && BodyGridCellMin.X <= BodyGridCellMax.X)
			{
				for (const TPair<int32, int32>& Edge : AnteriorRimEdges)
				{
					if (!GarmGeo.WorldPositions.IsValidIndex(Edge.Key) || !GarmGeo.WorldPositions.IsValidIndex(Edge.Value)) continue;
					const FVector& PA = GarmGeo.WorldPositions[Edge.Key];
					const FVector& PB = GarmGeo.WorldPositions[Edge.Value];
					if (PA.ContainsNaN() || PB.ContainsNaN() || PA.GetAbsMax() > 1.0e5 || PB.GetAbsMax() > 1.0e5) continue;
					const FVector Mid = 0.5 * (PA + PB);
					// Only audit anterior chest/breast zone (exclude high back-neck collar/shoulder tangency)
					if (FVector::DotProduct(Mid - TorsoOrigin, TorsoFwd) < ChestMidFwd) continue;
					const FVector RelMin = PA.ComponentMin(PB) - TorsoOrigin;
					const FVector RelMax = PA.ComponentMax(PB) - TorsoOrigin;
					const FIntVector RawMin(
						FMath::FloorToInt(RelMin.X / BodyGrid.CellSizeCm) - 1,
						FMath::FloorToInt(RelMin.Y / BodyGrid.CellSizeCm) - 1,
						FMath::FloorToInt(RelMin.Z / BodyGrid.CellSizeCm) - 1);
					const FIntVector RawMax(
						FMath::FloorToInt(RelMax.X / BodyGrid.CellSizeCm) + 1,
						FMath::FloorToInt(RelMax.Y / BodyGrid.CellSizeCm) + 1,
						FMath::FloorToInt(RelMax.Z / BodyGrid.CellSizeCm) + 1);
					const FIntVector CMin = RawMin.ComponentMax(BodyGridCellMin);
					const FIntVector CMax = RawMax.ComponentMin(BodyGridCellMax);
					if (CMin.X > CMax.X || CMin.Y > CMax.Y || CMin.Z > CMax.Z) continue;
					bool bEdgePierced = false;
					float EdgePenMm = 0.0f;
					TSet<int32> SeenTris;
					for (int32 cz = CMin.Z; cz <= CMax.Z && !bEdgePierced; ++cz)
					{
						for (int32 cy = CMin.Y; cy <= CMax.Y && !bEdgePierced; ++cy)
						{
							for (int32 cx = CMin.X; cx <= CMax.X && !bEdgePierced; ++cx)
							{
								if (const auto* Bucket = BodyGrid.Cells.Find(FIntVector(cx, cy, cz)))
								{
									for (int32 TIdx : *Bucket)
									{
										bool bAlready = false;
										SeenTris.Add(TIdx, &bAlready);
										if (bAlready) continue;
										const ExtremePoseInternal::FSimpleTriGrid::FTri& BT = BodyGrid.Tris[TIdx];
										if (FVector::DotProduct(BT.OutN, TorsoFwd) < 0.20) continue; // Anterior chest/breast triangles
										double HitT = 0.0;
										FVector HitP = FVector::ZeroVector;
										if (OpenNecklineInternal::SegmentHitsTriangleStrict(PA, PB, BT.P0, BT.P1, BT.P2, HitT, HitP))
										{
											// Signed penetration depth of the deeper endpoint behind the hit triangle's outward normal
											const double DepA = -FVector::DotProduct(PA - HitP, BT.OutN);
											const double DepB = -FVector::DotProduct(PB - HitP, BT.OutN);
											const float PenMm = static_cast<float>(FMath::Max(DepA, DepB) * 10.0);
											if (PenMm >= 2.0f)
											{
												bEdgePierced = true;
												EdgePenMm = PenMm;
												break;
											}
										}
									}
								}
							}
						}
					}
					if (bEdgePierced)
					{
						++Samp.RimEdgeBreastPierceCount;
						Samp.WorstRimEdgePierceDepthMm = FMath::Max(Samp.WorstRimEdgePierceDepthMm, EdgePenMm);
						FOpticsVertexOffender Off;
						Off.VertexIndex = Edge.Key;
						Off.FrameIndex = cp;
						Off.IssueType = TEXT("NECKLINE_RIM_EDGE_PIERCE");
						Off.RegionName = TEXT("AnteriorNecklineRim");
						Off.LocationCm = Mid;
						Off.SeverityMm = EdgePenMm;
						Off.Detail = FString::Printf(TEXT("cp=%d(t=%.2fs) Neckline border edge [%d-%d] pierces body breast triangle (depth=%.1fmm)"), cp, TargetT, Edge.Key, Edge.Value, EdgePenMm);
						PushBoundedOpticsOffender(AllOffenders, MoveTemp(Off), 24);
					}
				}
			}

			if (Samp.TorsoPitchFromUpDeg > VizBestLeanPitch)
			{
				VizBestLeanPitch = Samp.TorsoPitchFromUpDeg;
				VizLeanBody = UpperBodyPts;
				VizLeanRim.Reset();
				VizLeanRim.Reserve(OrderedRimVerts.Num());
				for (int32 gv : OrderedRimVerts)
				{
					if (GarmGeo.WorldPositions.IsValidIndex(gv)) VizLeanRim.Add(GarmGeo.WorldPositions[gv]);
				}
				VizLeanLeftApex = LeftApexW;
				VizLeanRightApex = RightApexW;
			}

			Checkpoints.Add(Samp);
		}

		FOpenNecklineOpticsReport FinalReport = EvaluateOpenNecklineFromCheckpoints(Checkpoints, Config);
		FinalReport.bUsedHardwareRhi = Report.bUsedHardwareRhi;
		FinalReport.bSteppedLiveClothSimulation = Report.bSteppedLiveClothSimulation;
		FinalReport.bUsedGpuVramCheckpoints = Report.bUsedGpuVramCheckpoints;
		FinalReport.TotalSimulatedSubsteps = TotalSubsteps;
		FinalReport.BodyTargetName = Report.BodyTargetName;
		FinalReport.GarmentTargetName = Report.GarmentTargetName;
		FinalReport.AnimationName = Report.AnimationName;
		FinalReport.DetectedNecklineRimVertexCount = Report.DetectedNecklineRimVertexCount;
		FinalReport.AnteriorRimVertexCount = Report.AnteriorRimVertexCount;
		FinalReport.ShoulderSaddleVertexCount = Report.ShoulderSaddleVertexCount;

		FinalizeTopOpticsOffenders(AllOffenders, 16);
		FinalReport.TopOffenders = MoveTemp(AllOffenders);

		if (!Config.OptionalDiagnosticStripPngPath.IsEmpty() && VizUprightBody.Num() > 0)
		{
			if (OpenNecklineInternal::ComposeOpenNecklineStripPng(
				Config.OptionalDiagnosticStripPngPath,
				Config.StripResolution,
				FinalReport,
				VizUprightBody,
				VizUprightRim,
				VizLeanBody.Num() > 0 ? VizLeanBody : VizUprightBody,
				VizLeanRim.Num() > 0 ? VizLeanRim : VizUprightRim,
				VizLeanLeftApex,
				VizLeanRightApex,
				VizFwdAxis,
				VizLeftAxis,
				VizUpAxis))
			{
				FinalReport.DiagnosticStripPngPath = FPaths::ConvertRelativePathToFull(Config.OptionalDiagnosticStripPngPath);
			}
		}

		FinalReport.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — OpenNeckline] %s (%s) Body=%s Garment=%s Anim=%s Checkpoints=%d RHI=%s LiveCloth=%d | Rim=%d(Ant=%d,Shldr=%d) | Pitch=%.1fdeg Twist=%.1fdeg | ShldrGap=%.1fmm AntGape=%.1fmm | MinMargin=%+.1fmm Snap=%.1fmm Kink=%.1fdeg Pierce=%d(%.1fmm) | Graze=%d Slip=%d CleanRecov=%d HonestCatch=%d"),
			FinalReport.bPassed ? TEXT("PASS") : TEXT("FAIL"),
			*FinalReport.FailureCode,
			*FinalReport.BodyTargetName,
			*FinalReport.GarmentTargetName,
			*FinalReport.AnimationName,
			FinalReport.EvaluatedCheckpointCount,
			FinalReport.bUsedHardwareRhi ? TEXT("GPU") : TEXT("CPU"),
			FinalReport.bSteppedLiveClothSimulation ? 1 : 0,
			FinalReport.DetectedNecklineRimVertexCount,
			FinalReport.AnteriorRimVertexCount,
			FinalReport.ShoulderSaddleVertexCount,
			FinalReport.PeakTorsoPitchFromUpDeg,
			FinalReport.PeakTorsoAxialTwistDeg,
			FinalReport.PeakShoulderSaddleGapP90Mm,
			FinalReport.PeakAnteriorNecklineGapeMm,
			FinalReport.MinRimToApexMarginMm,
			FinalReport.PeakRimSingleStepSnapMm,
			FinalReport.PeakRimApexSnagKinkDeg,
			FinalReport.PeakRimEdgeBreastPierceCount,
			FinalReport.WorstRimEdgePierceDepthMm,
			FinalReport.bDetectedApexGrazing ? 1 : 0,
			FinalReport.bDetectedRimSlippedPastApex ? 1 : 0,
			FinalReport.bRecoveredCleanlyOnStandUp ? 1 : 0,
			FinalReport.bHonestlyCaughtUnderBustOnStandUp ? 1 : 0);
		OpenNecklineInternal::PopulateOpenNecklineJson(FinalReport);
		return FinalReport;
	}
}

#endif // ADO_WITH_EXTREME_POSE_OPTICS

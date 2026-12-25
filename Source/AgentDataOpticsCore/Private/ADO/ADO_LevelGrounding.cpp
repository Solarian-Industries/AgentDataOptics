// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "ADO/ADO_LevelGrounding.h"

#if ADO_WITH_LEVEL_GROUNDING

#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "Components/ChildActorComponent.h"
#include "Components/DynamicMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/MeshComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/ShapeComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/HitResult.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "Misc/Paths.h"

namespace ADO_NS
{
	namespace LevelGroundingInternal
	{
		bool RayTriangleDownZ(
			const FVector& Origin,
			const FVector& V0,
			const FVector& V1,
			const FVector& V2,
			double& OutHitZ,
			FVector& OutNormal)
		{
			// Vertical ray along (0, 0, -1) from Origin: barycentric test in XY
			const double MinX = FMath::Min3(V0.X, V1.X, V2.X);
			const double MaxX = FMath::Max3(V0.X, V1.X, V2.X);
			const double MinY = FMath::Min3(V0.Y, V1.Y, V2.Y);
			const double MaxY = FMath::Max3(V0.Y, V1.Y, V2.Y);
			if (Origin.X < MinX - 1e-4 || Origin.X > MaxX + 1e-4 || Origin.Y < MinY - 1e-4 || Origin.Y > MaxY + 1e-4)
			{
				return false;
			}
			const double D00 = (V1.X - V0.X) * (V2.Y - V0.Y) - (V2.X - V0.X) * (V1.Y - V0.Y);
			if (FMath::Abs(D00) < 1e-9)
			{
				return false;
			}
			const double Inv = 1.0 / D00;
			const double W1 = ((Origin.X - V0.X) * (V2.Y - V0.Y) - (V2.X - V0.X) * (Origin.Y - V0.Y)) * Inv;
			const double W2 = ((V1.X - V0.X) * (Origin.Y - V0.Y) - (Origin.X - V0.X) * (V1.Y - V0.Y)) * Inv;
			const double W0 = 1.0 - W1 - W2;
			if (W0 < -1e-4 || W1 < -1e-4 || W2 < -1e-4)
			{
				return false;
			}
			OutHitZ = W0 * V0.Z + W1 * V1.Z + W2 * V2.Z;
			// UE left-handed outward triangle winding: Cross(V2 - V0, V1 - V0)
			OutNormal = FVector::CrossProduct(V2 - V0, V1 - V0).GetSafeNormal();
			return true;
		}
	}

	FLevelGroundingReport RunLevelGroundingDataOptics(
		UWorld* World,
		const TArray<AActor*>& TargetActors,
		float MaxAllowedHoverMm,
		float MaxAllowedSinkMm,
		float TraceSearchDistanceCm,
		const FString& OptionalDiagnosticStripPngPath)
	{
		FLevelGroundingReport Report;
		if (!World)
		{
			Report.SummaryLog = TEXT("[AgentDataOptics — LevelGrounding] Failed: World is null.");
			return Report;
		}

		auto IsRenderableMeshPrim = [](const UPrimitiveComponent* P, bool bAllowInstancedMesh = false) -> bool
		{
			if (!P || !P->IsVisible() || !P->IsRegistered() || P->bHiddenInGame || P->IsEditorOnly()) return false;
			if (Cast<UShapeComponent>(P) != nullptr) return false;
			// Exclude ISM/HISM/Foliage components ONLY from single-transform CPU software extraction;
			// Chaos physics line traces handle per-instance ISM/HISM/PCG floor collision accurately!
			if (!bAllowInstancedMesh && Cast<UInstancedStaticMeshComponent>(P) != nullptr) return false;
			if (P->ComponentHasTag(TEXT("ADO_Ignore")) || P->ComponentHasTag(TEXT("PP_Internal_IKRetargetSource"))) return false;
			return true;
		};

		auto IsActorHiddenForAudit = [](const AActor* Act) -> bool
		{
			if (!Act || Act->IsHidden()) return true;
#if WITH_EDITOR
			if (Act->IsHiddenEd()) return true;
#endif
			return false;
		};

		auto IsEnvironmentSurfaceName = [](const FString& RawText) -> bool
		{
			// Tokenize on non-alphabetic delimiters (including digits, because UE 5.9 FActorLabelUtilities::SetActorLabelUnique
			// appends digits without separators: "Floor2", "SkySphere2") so "MainLevel_Floor", "Floor2", "Floor_01",
			// "Ground_Plane", and "SM_SkySphere" are excluded while props like "Background_Rock", "FloorLamp2", and
			// "Skybridge_Prop" are NOT skipped by blind substring matching.
			FString Token;
			auto CheckToken = [&]() -> bool
			{
				if (Token.IsEmpty()) return false;
				const bool bMatch =
					Token == TEXT("floor") || Token == TEXT("ground") || Token == TEXT("sky") ||
					Token == TEXT("floorslab") || Token == TEXT("floorplane") || Token == TEXT("groundplane") ||
					Token == TEXT("skysphere") || Token == TEXT("skydome") ||
					Token == TEXT("terrain") || Token == TEXT("landscape") || Token == TEXT("backdrop");
				Token.Reset();
				return bMatch;
			};
			for (TCHAR Ch : RawText)
			{
				if (FChar::IsAlpha(Ch))
				{
					Token.AppendChar(FChar::ToLower(Ch));
				}
				else if (CheckToken())
				{
					return true;
				}
			}
			return CheckToken();
		};

		auto IsMeshPrimWithValidAsset = [](const UPrimitiveComponent* P) -> bool
		{
			if (const UStaticMeshComponent* SMC = Cast<UStaticMeshComponent>(P))
			{
				return SMC->GetStaticMesh() != nullptr;
			}
			if (const USkinnedMeshComponent* SkC = Cast<USkinnedMeshComponent>(P))
			{
				return SkC->GetSkinnedAsset() != nullptr;
			}
			if (const UDynamicMeshComponent* DMC = Cast<UDynamicMeshComponent>(P))
			{
				return DMC->GetMesh() != nullptr && DMC->GetMesh()->VertexCount() > 0;
			}
			// Accept solid UMeshComponent subclasses (UGeometryCacheComponent, UGeometryCollectionComponent,
			// UProceduralMeshComponent, custom user UMeshComponents) while excluding non-groundable visual/FX
			// UMeshComponents (Groom, 3D Widget, HeterogeneousVolume, hanging Cable, and Paper2D sprites).
			if (Cast<UMeshComponent>(P) != nullptr)
			{
				const FString ClsName = P->GetClass() ? P->GetClass()->GetName() : FString();
				if (ClsName.Contains(TEXT("GroomComponent")) ||
					ClsName.Contains(TEXT("WidgetComponent")) ||
					ClsName.Contains(TEXT("HeterogeneousVolumeComponent")) ||
					ClsName.Contains(TEXT("CableComponent")) ||
					ClsName.Contains(TEXT("PaperSpriteComponent")) ||
					ClsName.Contains(TEXT("PaperFlipbookComponent")) ||
					ClsName.Contains(TEXT("PaperTileMapComponent")))
				{
					return false;
				}
				if (ClsName.Contains(TEXT("GeometryCollectionComponent")))
				{
					if (const FObjectPropertyBase* RestProp = FindFProperty<FObjectPropertyBase>(P->GetClass(), TEXT("RestCollection")))
					{
						return RestProp->GetObjectPropertyValue_InContainer(P) != nullptr;
					}
				}
				if (ClsName.Contains(TEXT("GeometryCacheComponent")))
				{
					if (const FObjectPropertyBase* CacheProp = FindFProperty<FObjectPropertyBase>(P->GetClass(), TEXT("GeometryCache")))
					{
						return CacheProp->GetObjectPropertyValue_InContainer(P) != nullptr;
					}
				}
				return true;
			}
			return false;
		};

		auto IsAutoDiscoverablePropPrim = [&](const UPrimitiveComponent* P) -> bool
		{
			if (!IsRenderableMeshPrim(P)) return false;
			if (const UStaticMeshComponent* SMC = Cast<UStaticMeshComponent>(P))
			{
				return SMC->GetStaticMesh() != nullptr;
			}
			if (const USkinnedMeshComponent* SkC = Cast<USkinnedMeshComponent>(P))
			{
				return SkC->GetSkinnedAsset() != nullptr;
			}
			if (const UDynamicMeshComponent* DMC = Cast<UDynamicMeshComponent>(P))
			{
				return DMC->GetMesh() != nullptr && DMC->GetMesh()->VertexCount() > 0;
			}
			return false;
		};

		TArray<AActor*> ActorsToAudit;
		if (TargetActors.Num() > 0)
		{
			for (AActor* Act : TargetActors)
			{
				if (Act && !Act->IsPendingKillPending())
				{
					ActorsToAudit.AddUnique(Act);
				}
			}
		}
		else
		{
			// Auto-discover visible mesh prop actors (excluding floor/terrain/sky/backdrop planes & editor-hidden actors)
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				AActor* Act = *It;
				if (IsActorHiddenForAudit(Act)) continue;
				const FString ClsL = Act->GetClass()->GetName().ToLower();
				bool bExcludedByNameOrLabel = IsEnvironmentSurfaceName(Act->GetName());
#if WITH_EDITOR
				bExcludedByNameOrLabel = bExcludedByNameOrLabel || IsEnvironmentSurfaceName(Act->GetActorLabel());
#endif
				if (bExcludedByNameOrLabel ||
					ClsL.Contains(TEXT("landscape")) || ClsL.Contains(TEXT("sky")) || ClsL.Contains(TEXT("brush")) ||
					ClsL.Contains(TEXT("worldsettings")) || ClsL.Contains(TEXT("light")) || ClsL.Contains(TEXT("foliage")))
				{
					continue;
				}
				TArray<UPrimitiveComponent*> Prims;
				Act->GetComponents<UPrimitiveComponent>(Prims);
				for (UPrimitiveComponent* P : Prims)
				{
					if (IsAutoDiscoverablePropPrim(P))
					{
						ActorsToAudit.Add(Act);
						break;
					}
				}
			}
		}

		// Lazily cache extracted world support meshes ONLY if a Chaos physics trace misses (prevents whole-level OOM/stalls!)
		struct FLazySupportPrim
		{
			UPrimitiveComponent* Prim = nullptr;
			AActor* Owner = nullptr;
			FBox CoarseBounds = FBox(ForceInit);
			bool bExtracted = false;
			bool bValidGeom = false;
			FActualGpuMeshReadbackData Geom;
			FBox ExactBounds = FBox(ForceInit);
		};
		TArray<FLazySupportPrim> LazySupportPrims;
		bool bScannedWorldSupportPrims = false;
		auto EnsureWorldSupportPrimsScanned = [&]()
		{
			if (bScannedWorldSupportPrims) return;
			bScannedWorldSupportPrims = true;
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				AActor* Act = *It;
				if (IsActorHiddenForAudit(Act)) continue;
				TArray<UPrimitiveComponent*> Prims;
				Act->GetComponents<UPrimitiveComponent>(Prims);
				for (UPrimitiveComponent* P : Prims)
				{
					if (!IsRenderableMeshPrim(P, /*bAllowInstancedMesh=*/true)) continue;
					const FBoxSphereBounds CoarseBSB = P->CalcBounds(P->GetComponentTransform());
					if (CoarseBSB.SphereRadius <= KINDA_SMALL_NUMBER || CoarseBSB.Origin.ContainsNaN() || CoarseBSB.BoxExtent.ContainsNaN()) continue;
					const FBox CoarseB = CoarseBSB.GetBox();
					if (!CoarseB.IsValid) continue;
					FLazySupportPrim Entry;
					Entry.Prim = P;
					Entry.Owner = Act;
					Entry.CoarseBounds = CoarseB;
					LazySupportPrims.Add(MoveTemp(Entry));
				}
			}
		};

		const float SafeSearchCm = FMath::Max(TraceSearchDistanceCm, 20.0f);
		const float UpwardSearchCm = FMath::Clamp(FMath::Max(40.0f, (MaxAllowedSinkMm * 0.1f) + 20.0f), 20.0f, SafeSearchCm);
		float WorstOverallSeverityMm = -1.0f;

		for (AActor* Act : ActorsToAudit)
		{
			TArray<UPrimitiveComponent*> Prims;
			Act->GetComponents<UPrimitiveComponent>(Prims);

			TArray<FVector> AllVerts;
			FBox Bounds(ForceInit);
			FBox FallbackBounds(ForceInit);
			for (UPrimitiveComponent* P : Prims)
			{
				if (!IsRenderableMeshPrim(P, /*bAllowInstancedMesh=*/true) || !IsMeshPrimWithValidAsset(P)) continue;
				FActualGpuMeshReadbackData Geom;
				if (ExtractActualWorldGeometryForPrimitive(P, Geom) && Geom.WorldPositions.Num() > 0)
				{
					for (int32 i = 0; i < Geom.WorldPositions.Num(); ++i)
					{
						if (Geom.ValidSectionVertexMask.IsValidIndex(i) && !Geom.ValidSectionVertexMask[i]) continue;
						const FVector& Pos = Geom.WorldPositions[i];
						if (Pos.ContainsNaN()) continue;
						Bounds += Pos;
						AllVerts.Add(Pos);
					}
				}
				else
				{
					const FBoxSphereBounds BSB = P->CalcBounds(P->GetComponentTransform());
					if (BSB.SphereRadius > KINDA_SMALL_NUMBER && BSB.GetBox().IsValid && !BSB.Origin.ContainsNaN() && !BSB.BoxExtent.ContainsNaN())
					{
						FallbackBounds += BSB.GetBox();
					}
				}
			}
			// Only use coarse CalcBounds when no mesh vertices could be extracted (prevents non-mesh
			// or empty components from pulling Bounds.Min.Z down and discarding real mesh footprint verts!).
			if (AllVerts.IsEmpty())
			{
				Bounds = FallbackBounds;
			}
			if (!Bounds.IsValid) continue;

			// Select bottom footprint vertices (within bottom 3 cm of bounding box min Z), capped to 32 points
			TArray<FVector> FootprintPts;
			const double FootBandZ = Bounds.Min.Z + 3.0;
			for (const FVector& V : AllVerts)
			{
				if (V.Z <= FootBandZ)
				{
					FootprintPts.Add(V);
				}
			}
			if (FootprintPts.Num() == 0)
			{
				const FVector C = Bounds.GetCenter();
				const FVector E = Bounds.GetExtent();
				FootprintPts.Add(FVector(C.X, C.Y, Bounds.Min.Z));
				FootprintPts.Add(FVector(C.X - E.X * 0.7, C.Y - E.Y * 0.7, Bounds.Min.Z));
				FootprintPts.Add(FVector(C.X + E.X * 0.7, C.Y - E.Y * 0.7, Bounds.Min.Z));
				FootprintPts.Add(FVector(C.X - E.X * 0.7, C.Y + E.Y * 0.7, Bounds.Min.Z));
				FootprintPts.Add(FVector(C.X + E.X * 0.7, C.Y + E.Y * 0.7, Bounds.Min.Z));
			}
			else if (FootprintPts.Num() > 32)
			{
				TArray<FVector> Sub;
				const int32 Step = FMath::Max(1, FootprintPts.Num() / 32);
				for (int32 i = 0; i < FootprintPts.Num(); i += Step) Sub.Add(FootprintPts[i]);
				FootprintPts = MoveTemp(Sub);
			}

			TSet<const AActor*> IgnoredSelfActors;
			TArray<AActor*> ActorQueue;
			IgnoredSelfActors.Add(Act);
			ActorQueue.Add(Act);
			for (int32 qi = 0; qi < ActorQueue.Num(); ++qi)
			{
				AActor* CurAct = ActorQueue[qi];
				if (!CurAct) continue;

				TArray<AActor*> AttachedChildren;
				CurAct->GetAttachedActors(AttachedChildren, /*bResetArray=*/true, /*bRecursivelyIncludeAttachedActors=*/true);
				for (AActor* Child : AttachedChildren)
				{
					if (Child && !IgnoredSelfActors.Contains(Child))
					{
						IgnoredSelfActors.Add(Child);
						ActorQueue.Add(Child);
					}
				}

				TArray<UChildActorComponent*> ChildActorComps;
				CurAct->GetComponents<UChildActorComponent>(ChildActorComps);
				for (UChildActorComponent* CAC : ChildActorComps)
				{
					if (AActor* ChildAct = CAC ? CAC->GetChildActor() : nullptr)
					{
						if (!IgnoredSelfActors.Contains(ChildAct))
						{
							IgnoredSelfActors.Add(ChildAct);
							ActorQueue.Add(ChildAct);
						}
					}
				}
			}

			FCollisionQueryParams QueryParams(SCENE_QUERY_STAT(ADOLevelGrounding), true);
			for (const AActor* IgnAct : IgnoredSelfActors)
			{
				QueryParams.AddIgnoredActor(IgnAct);
			}

			TArray<float> SignedGapsMm;
			double SlopeSumDeg = 0.0;
			int32 SlopeCount = 0;

			for (const FVector& Pt : FootprintPts)
			{
				// Start above the bottom vertex by at least UpwardSearchCm and up to actor top + 5 cm (capped by SafeSearchCm)
				// so deeply buried tall actors still detect the intersecting ground plane while overhead shelves are stepped past!
				const double ActorTopSearchZ = FMath::Min(Bounds.Max.Z + 5.0, Pt.Z + static_cast<double>(SafeSearchCm));
				const double StartZ = FMath::Max(Pt.Z + static_cast<double>(UpwardSearchCm), ActorTopSearchZ);
				const double EndZ = Pt.Z - static_cast<double>(SafeSearchCm);

				bool bGotDownwardHit = false;
				double BestDownwardDist = 1e12;
				double BestDownwardZ = -1e12;
				FVector BestDownwardN = FVector::UpVector;

				bool bGotUpwardBurialHit = false;
				double BestUpwardBurialDist = 1e12;
				double BestUpwardBurialZ = -1e12;
				FVector BestUpwardBurialN = FVector::UpVector;

				auto ConsiderSupportHit = [&](double HitZ, const FVector& Normal)
				{
					// Prefer floor surfaces at or below the footprint (allowing 0.5 cm micro-tolerance),
					// and only consider surfaces above Pt.Z when they intersect the actor's vertical body (HitZ <= Bounds.Max.Z),
					// distinguishing genuine terrain burial from overhead shelves/awnings!
					if (HitZ <= Pt.Z + 0.5)
					{
						const double Dist = FMath::Abs(Pt.Z - HitZ);
						if (!bGotDownwardHit || Dist < BestDownwardDist)
						{
							bGotDownwardHit = true;
							BestDownwardDist = Dist;
							BestDownwardZ = HitZ;
							BestDownwardN = Normal;
						}
					}
					else if (HitZ <= Bounds.Max.Z + 0.5)
					{
						const double Dist = HitZ - Pt.Z;
						if (!bGotUpwardBurialHit || Dist < BestUpwardBurialDist)
						{
							bGotUpwardBurialHit = true;
							BestUpwardBurialDist = Dist;
							BestUpwardBurialZ = HitZ;
							BestUpwardBurialN = Normal;
						}
					}
				};

				// Iteratively step downward past blocking hits (LineTraceMultiByChannel stops at the FIRST ECR_Block hit in UE 5.9!)
				FCollisionQueryParams StepParams = QueryParams;
				double CurZ = StartZ;
				int32 HiddenSkipBudget = 32;
				int32 PenetrationSkipBudget = 128;
				for (int32 StepIter = 0; StepIter < 24 && CurZ > EndZ + 0.5; ++StepIter)
				{
					FHitResult Hit;
					const FVector StepStart(Pt.X, Pt.Y, CurZ);
					const FVector StepEnd(Pt.X, Pt.Y, EndZ);
					if (!World->LineTraceSingleByChannel(Hit, StepStart, StepEnd, ECC_Visibility, StepParams) || !Hit.bBlockingHit)
					{
						break;
					}
					UPrimitiveComponent* HitComp = Hit.GetComponent();
					// Read HitComp->GetOwner() instead of Hit.GetActor():
					// 1) Avoids hydrating Lightweight Instances (PCG/Foliage) via UActorInstanceManagerInterface::FindOrCreateActor
					//    during a read-only audit (ActorInstanceHandle.cpp:332-335).
					// 2) Allows actor-less floors such as BSP UModelComponent (owned by ULevel, GetOwner()==nullptr)
					//    and PreviewScene floors instead of discarding them via IsActorHiddenForAudit(nullptr).
					AActor* HitAct = HitComp ? HitComp->GetOwner() : nullptr;
					if ((HitAct && IsActorHiddenForAudit(HitAct)) || (HitComp && !IsRenderableMeshPrim(HitComp, /*bAllowInstancedMesh=*/true)))
					{
						if (HitComp)
						{
							StepParams.AddIgnoredComponent(HitComp);
						}
						else if (HitAct)
						{
							StepParams.AddIgnoredActor(HitAct);
						}
						else
						{
							CurZ -= 5.0;
						}
						if (HiddenSkipBudget-- > 0)
						{
							--StepIter;
						}
						continue;
					}
					if (!Hit.bStartPenetrating)
					{
						const FVector N = Hit.ImpactNormal.GetSafeNormal();
						if (N.Z > 0.1)
						{
							ConsiderSupportHit(Hit.ImpactPoint.Z, N);
						}
						CurZ = Hit.ImpactPoint.Z - 0.5;
					}
					else if (HitComp)
					{
						const FBox HitBox = HitComp->Bounds.GetBox();
						if (HitBox.IsValid && HitBox.Min.Z > Pt.Z + 0.5)
						{
							// Strictly overhead component that cannot contain the floor under Pt: ignore it without
							// jumping CurZ downward so we never leap past another component's supporting surface inside its AABB.
							StepParams.AddIgnoredComponent(HitComp);
							if (HiddenSkipBudget-- > 0)
							{
								--StepIter;
							}
						}
						else
						{
							// Component extends to or below Pt.Z (e.g. single-mesh room/building with both roof and floor,
							// or deeply buried solid floor): do NOT ignore HitComp or we will fall straight through its floor!
							// Step downward in fixed 5 cm increments with a dedicated penetration-exit budget so thick roofs
							// exit cleanly without leaping past intermediate floors inside the same mesh.
							if (PenetrationSkipBudget > 0)
							{
								--PenetrationSkipBudget;
								--StepIter;
								CurZ -= 5.0;
							}
							else if (CurZ > Pt.Z + 5.5)
							{
								CurZ = Pt.Z + 0.5;
							}
							else
							{
								CurZ -= 5.0;
							}
						}
					}
					else
					{
						// Advance past the penetrating surface thickness
						CurZ -= 5.0;
					}
				}

				bool bGotHit = false;
				double BestSurfaceZ = -1e12;
				FVector BestNormal = FVector::UpVector;
				// If a surface intersects the actor's buried bottom (upward burial hit) AND is closer than any sub-floor below, choose burial;
				// otherwise prefer the closest downward floor hit!
				if (bGotDownwardHit && (!bGotUpwardBurialHit || BestDownwardDist <= BestUpwardBurialDist))
				{
					bGotHit = true;
					BestSurfaceZ = BestDownwardZ;
					BestNormal = BestDownwardN;
				}
				else if (bGotUpwardBurialHit)
				{
					bGotHit = true;
					BestSurfaceZ = BestUpwardBurialZ;
					BestNormal = BestUpwardBurialN;
				}

				if (!bGotHit)
				{
					// Software geometry fallback (lazily extracted only for spatially overlapping world meshes):
					EnsureWorldSupportPrimsScanned();
					bool bGotAny = false;
					double BestAnyDist = 1e12;
					double BestAnyZ = -1e12;
					FVector BestAnyN = FVector::UpVector;

					for (FLazySupportPrim& Entry : LazySupportPrims)
					{
						if (IgnoredSelfActors.Contains(Entry.Owner)) continue;
						const FBox& CB = Entry.CoarseBounds;
						if (Pt.X < CB.Min.X - 1.0 || Pt.X > CB.Max.X + 1.0 || Pt.Y < CB.Min.Y - 1.0 || Pt.Y > CB.Max.Y + 1.0)
						{
							continue;
						}
						if (!Entry.bExtracted)
						{
							Entry.bExtracted = true;
							if (ExtractActualWorldGeometryForPrimitive(Entry.Prim, Entry.Geom) && Entry.Geom.WorldPositions.Num() > 0)
							{
								FBox ExactB(ForceInit);
								for (int32 vi = 0; vi < Entry.Geom.WorldPositions.Num(); ++vi)
								{
									if (Entry.Geom.ValidSectionVertexMask.IsValidIndex(vi) && !Entry.Geom.ValidSectionVertexMask[vi]) continue;
									const FVector& WP = Entry.Geom.WorldPositions[vi];
									if (!WP.ContainsNaN()) ExactB += WP;
								}
								if (ExactB.IsValid)
								{
									Entry.ExactBounds = ExactB;
									Entry.bValidGeom = true;
								}
							}
						}
						if (!Entry.bValidGeom) continue;
						const FBox& SB = Entry.ExactBounds;
						if (Pt.X < SB.Min.X - 1.0 || Pt.X > SB.Max.X + 1.0 || Pt.Y < SB.Min.Y - 1.0 || Pt.Y > SB.Max.Y + 1.0)
						{
							continue;
						}
						const FActualGpuMeshReadbackData& SM = Entry.Geom;
						const int32 NumTris = SM.Indices.Num() / 3;
						for (int32 t = 0; t < NumTris; ++t)
						{
							const int32 I0 = static_cast<int32>(SM.Indices[t * 3 + 0]);
							const int32 I1 = static_cast<int32>(SM.Indices[t * 3 + 1]);
							const int32 I2 = static_cast<int32>(SM.Indices[t * 3 + 2]);
							if (!SM.WorldPositions.IsValidIndex(I0) || !SM.WorldPositions.IsValidIndex(I1) || !SM.WorldPositions.IsValidIndex(I2)) continue;
							if ((SM.ValidSectionVertexMask.IsValidIndex(I0) && !SM.ValidSectionVertexMask[I0]) ||
								(SM.ValidSectionVertexMask.IsValidIndex(I1) && !SM.ValidSectionVertexMask[I1]) ||
								(SM.ValidSectionVertexMask.IsValidIndex(I2) && !SM.ValidSectionVertexMask[I2]))
							{
								continue;
							}
							const FVector& V0 = SM.WorldPositions[I0];
							const FVector& V1 = SM.WorldPositions[I1];
							const FVector& V2 = SM.WorldPositions[I2];
							if (V0.ContainsNaN() || V1.ContainsNaN() || V2.ContainsNaN()) continue;
							double HitZ = 0.0;
							FVector HitN;
							if (LevelGroundingInternal::RayTriangleDownZ(Pt, V0, V1, V2, HitZ, HitN))
							{
								if (HitZ <= StartZ && HitZ >= EndZ)
								{
									if (HitN.Z > 0.1)
									{
										ConsiderSupportHit(HitZ, HitN);
									}
									else if (HitZ <= Bounds.Max.Z + 0.5)
									{
										const double Dist = FMath::Abs(Pt.Z - HitZ);
										if (!bGotAny || Dist < BestAnyDist)
										{
											bGotAny = true;
											BestAnyDist = Dist;
											BestAnyZ = HitZ;
											BestAnyN = (HitN.Z < 0.0) ? -HitN : HitN;
										}
									}
								}
							}
						}
					}

					if (bGotDownwardHit && (!bGotUpwardBurialHit || BestDownwardDist <= BestUpwardBurialDist))
					{
						bGotHit = true;
						BestSurfaceZ = BestDownwardZ;
						BestNormal = BestDownwardN;
					}
					else if (bGotUpwardBurialHit)
					{
						bGotHit = true;
						BestSurfaceZ = BestUpwardBurialZ;
						BestNormal = BestUpwardBurialN;
					}
					else if (bGotAny)
					{
						bGotHit = true;
						BestSurfaceZ = BestAnyZ;
						BestNormal = BestAnyN;
					}
				}

				if (bGotHit)
				{
					// Positive = floating above surface, Negative = sunk below surface
					const float GapMm = static_cast<float>((Pt.Z - BestSurfaceZ) * 10.0);
					SignedGapsMm.Add(GapMm);
					SlopeSumDeg += FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(BestNormal.Z, -1.0, 1.0)));
					++SlopeCount;
				}
			}

			FLevelGroundedActorMetric M;
			M.ActorName = Act->GetName();
			M.BottomCenterWorld = FVector(Bounds.GetCenter().X, Bounds.GetCenter().Y, Bounds.Min.Z);
			M.bHasSupportingSurface = (SignedGapsMm.Num() > 0);
			if (M.bHasSupportingSurface)
			{
				SignedGapsMm.Sort();
				M.MinGapToSurfaceMm = SignedGapsMm[0];
				M.P50GapToSurfaceMm = SignedGapsMm[SignedGapsMm.Num() / 2];
				M.MaxGapToSurfaceMm = SignedGapsMm.Last();
				M.SurfaceSlopeDeg = (SlopeCount > 0) ? static_cast<float>(SlopeSumDeg / static_cast<double>(SlopeCount)) : 0.0f;
				M.bFloating = (M.MinGapToSurfaceMm > MaxAllowedHoverMm);
				M.bSunk = (M.P50GapToSurfaceMm < -MaxAllowedSinkMm);
			}
			else
			{
				++Report.UnsupportedActorCount;
				constexpr float UnsupportedSevMm = 1.0e5f;
				if (UnsupportedSevMm > WorstOverallSeverityMm)
				{
					WorstOverallSeverityMm = UnsupportedSevMm;
					Report.WorstActorName = M.ActorName;
				}
			}

			if (M.bFloating)
			{
				++Report.FloatingActorCount;
				if (M.MinGapToSurfaceMm > Report.WorstFloatingGapMm)
				{
					Report.WorstFloatingGapMm = M.MinGapToSurfaceMm;
				}
				if (M.MinGapToSurfaceMm > WorstOverallSeverityMm)
				{
					WorstOverallSeverityMm = M.MinGapToSurfaceMm;
					Report.WorstActorName = M.ActorName;
				}
			}
			if (M.bSunk)
			{
				++Report.SunkActorCount;
				const float DepthMm = -M.P50GapToSurfaceMm;
				if (DepthMm > Report.WorstSunkDepthMm)
				{
					Report.WorstSunkDepthMm = DepthMm;
				}
				if (DepthMm > WorstOverallSeverityMm)
				{
					WorstOverallSeverityMm = DepthMm;
					Report.WorstActorName = M.ActorName;
				}
			}

			Report.ActorMetrics.Add(MoveTemp(M));
		}

		Report.AuditedActorCount = Report.ActorMetrics.Num();
		Report.bPassed = (Report.AuditedActorCount > 0 && Report.FloatingActorCount == 0 && Report.SunkActorCount == 0 && Report.UnsupportedActorCount == 0);

		if (!OptionalDiagnosticStripPngPath.IsEmpty() && Report.ActorMetrics.Num() > 0)
		{
			const int32 W = 1080;
			const int32 RowH = 26;
			const int32 H = FMath::Clamp(72 + Report.ActorMetrics.Num() * RowH, 160, 1024);
			TArray<FColor> Canvas;
			Canvas.Init(FColor(18, 20, 24, 255), W * H);
			DrawBitmapText(
				Canvas, W, H,
				FString::Printf(TEXT("LEVEL GROUNDING: %s | AUDITED=%d FLOAT=%d SUNK=%d UNSUP=%d"),
					Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
					Report.AuditedActorCount, Report.FloatingActorCount, Report.SunkActorCount, Report.UnsupportedActorCount),
				12, 12, Report.bPassed ? FColor(60, 220, 110, 255) : FColor(245, 70, 70, 255), 2);

			const int32 MaxRows = (H - 56) / RowH;
			for (int32 i = 0; i < FMath::Min(Report.ActorMetrics.Num(), MaxRows); ++i)
			{
				const FLevelGroundedActorMetric& M = Report.ActorMetrics[i];
				const FColor Col = M.bFloating ? FColor(255, 65, 230, 255)
					: (M.bSunk ? FColor(245, 70, 70, 255)
					: (!M.bHasSupportingSurface ? FColor(245, 195, 50, 255) : FColor(60, 220, 110, 255)));
				const FString Line = FString::Printf(
					TEXT("%s | MIN=%+.1fMM P50=%+.1fMM SLOPE=%.1fDEG | %s"),
					*M.ActorName.Left(24), M.MinGapToSurfaceMm, M.P50GapToSurfaceMm, M.SurfaceSlopeDeg,
					M.bFloating ? TEXT("FLOAT") : (M.bSunk ? TEXT("SUNK") : (!M.bHasSupportingSurface ? TEXT("NO_FLOOR") : TEXT("OK"))));
				DrawBitmapText(Canvas, W, H, Line, 12, 48 + i * RowH, Col, 2);
			}
			if (SaveColorBufferToPng(OptionalDiagnosticStripPngPath, W, H, Canvas))
			{
				Report.DiagnosticStripPngPath = FPaths::ConvertRelativePathToFull(OptionalDiagnosticStripPngPath);
			}
		}

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — LevelGrounding] %s | Audited=%d Floating=%d (Worst=%.1fmm) Sunk=%d (Worst=%.1fmm) Unsupported=%d"),
			Report.bPassed ? TEXT("PASS") : TEXT("FAIL"),
			Report.AuditedActorCount, Report.FloatingActorCount, Report.WorstFloatingGapMm,
			Report.SunkActorCount, Report.WorstSunkDepthMm, Report.UnsupportedActorCount);
		return Report;
	}
}

#endif // ADO_WITH_LEVEL_GROUNDING

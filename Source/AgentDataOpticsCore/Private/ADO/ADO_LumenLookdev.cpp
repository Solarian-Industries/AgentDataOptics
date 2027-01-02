// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "ADO/ADO_LumenLookdev.h"

#if ADO_WITH_LUMEN_LOOKDEV

#include "ADO/ADO_OptionalBackends.h"
#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "Components/LightComponent.h"
#include "Components/LocalLightComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/ShapeComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/SpotLightComponent.h"
#include "Components/StaticMeshComponent.h"
#if WITH_EDITOR
#include "Editor.h"
#endif
#include "Engine/PostProcessVolume.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkinnedAssetCommon.h"
#include "Engine/StaticMesh.h"
#include "Engine/TextureCubeArray.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "HAL/IConsoleManager.h"
#include "MaterialCachedData.h"
#include "Materials/Material.h"
#include "Materials/MaterialAttributeDefinitionMap.h"
#include "Materials/MaterialExpressionActorPositionWS.h"
#include "Materials/MaterialExpressionCurveAtlasRowParameter.h"
#include "Materials/MaterialExpressionCustomOutput.h"
#include "Materials/MaterialExpressionFeatureLevelSwitch.h"
#include "Materials/MaterialExpressionFunctionInput.h"
#include "Materials/MaterialExpressionFunctionOutput.h"
#include "Materials/MaterialExpressionMakeMaterialAttributes.h"
#include "Materials/MaterialExpressionMaterialAttributeLayers.h"
#include "Materials/MaterialExpressionMaterialFunctionCall.h"
#include "Materials/MaterialExpressionQualitySwitch.h"
#include "Materials/MaterialExpressionSetMaterialAttributes.h"
#include "Materials/MaterialExpressionShadingPathSwitch.h"
#include "Materials/MaterialExpressionStaticSwitch.h"
#include "Materials/MaterialExpressionStaticSwitchParameter.h"
#include "Materials/MaterialExpressionSwitch.h"
#include "Materials/MaterialExpressionTextureBase.h"
#include "Materials/MaterialExpressionTextureObjectParameter.h"
#include "Materials/MaterialExpressionTextureSample.h"
#include "Materials/MaterialExpressionTextureSampleParameter.h"
#include "Materials/MaterialExpressionTextureSampleParameterCubeArray.h"
#include "Materials/MaterialFunction.h"
#include "Materials/MaterialFunctionInstance.h"
#include "Materials/MaterialFunctionInterface.h"
#include "Materials/MaterialInstance.h"
#include "Materials/MaterialInterface.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "PrimitiveSceneProxy.h"
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "RenderingThread.h"
#include "UObject/SavePackage.h"
#include "UObject/UnrealType.h"

namespace ADO_NS
{
	namespace LumenLookdevDetail
	{
		static bool IsBackdropNameMatch(const FString& Name)
		{
			return Name.Contains(TEXT("Footage"), ESearchCase::IgnoreCase) ||
				Name.Contains(TEXT("ImagePlane"), ESearchCase::IgnoreCase) ||
				Name.Contains(TEXT("MediaPlate"), ESearchCase::IgnoreCase) ||
				Name.Contains(TEXT("Backdrop"), ESearchCase::IgnoreCase);
		}

		static bool IsUnlitFlatPlaneComponent(UStaticMeshComponent* SMC, FString* OutUnlitMaterialName = nullptr)
		{
			if (!SMC) return false;
			UStaticMesh* SM = SMC->GetStaticMesh();
			if (!SM) return false;

			bool bHasUnlitMaterial = false;
			const int32 NumMats = FMath::Max(SMC->GetNumMaterials(), SM->GetStaticMaterials().Num());
			for (int32 i = 0; i < NumMats; ++i)
			{
				UMaterialInterface* Mat = SMC->GetMaterial(i);
				if (!Mat && SM->GetStaticMaterials().IsValidIndex(i))
				{
					Mat = SM->GetMaterial(i);
				}
				if (Mat && Mat->GetShadingModels().HasShadingModel(MSM_Unlit))
				{
					bHasUnlitMaterial = true;
					if (OutUnlitMaterialName) *OutUnlitMaterialName = Mat->GetName();
					break;
				}
			}
			if (!bHasUnlitMaterial) return false;

			const FVector LocalExt = SM->GetBoundingBox().GetExtent() * SMC->GetComponentScale().GetAbs();
			double E[3] = { LocalExt.X, LocalExt.Y, LocalExt.Z };
			if (E[0] > E[1]) Swap(E[0], E[1]);
			if (E[1] > E[2]) Swap(E[1], E[2]);
			if (E[0] > E[1]) Swap(E[0], E[1]);
			return (E[2] >= 1.0 && E[1] >= 1.0 && (E[0] <= 2.0 || E[0] <= E[2] * 0.05));
		}

		/** True when the component is a backdrop that casts shadows or counts in distance field lighting. */
		static bool FindLightingBackdrop(UStaticMeshComponent* SMC, FLightingBackdrop& Out)
		{
			if (!SMC || !SMC->GetStaticMesh()) return false;

			const IConsoleVariable* MdfCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.GenerateMeshDistanceFields"));
			const bool bMeshDistanceFieldsActive = (MdfCVar != nullptr) && (MdfCVar->GetInt() != 0);
			Out.bCastsShadow = SMC->CastShadow;
			Out.bInDistanceFieldLighting = bMeshDistanceFieldsActive && SMC->bAffectDistanceFieldLighting;
			if (!Out.bCastsShadow && !Out.bInDistanceFieldLighting) return false;

			const AActor* Owner = SMC->GetOwner();
			const FString OwnerName = Owner ? Owner->GetName() : TEXT("Component");
			Out.ActorLabel = OwnerName;
#if WITH_EDITOR
			if (Owner && !Owner->GetActorLabel().IsEmpty()) Out.ActorLabel = Owner->GetActorLabel();
#endif
			Out.ComponentPath = FString::Printf(TEXT("%s.%s"), *OwnerName, *SMC->GetName());
			Out.MeshName = SMC->GetStaticMesh()->GetName();
			const UMaterialInterface* FirstMaterial = SMC->GetMaterial(0);
			Out.MaterialName = FirstMaterial ? FirstMaterial->GetName() : TEXT("none");

			if (IsUnlitFlatPlaneComponent(SMC, &Out.MaterialName)) Out.Reason = TEXT("flat or very thin, with an unlit material");
			else if (IsBackdropNameMatch(Out.ActorLabel)) Out.Reason = TEXT("its label names it a backdrop");
			else if (IsBackdropNameMatch(OwnerName) || IsBackdropNameMatch(SMC->GetName())) Out.Reason = TEXT("its object name names it a backdrop");
			else if (IsBackdropNameMatch(Out.MeshName)) Out.Reason = TEXT("its mesh name names it a backdrop");
			else return false;
			return true;
		}

		static FString DescribeBackdrops(const TArray<FLightingBackdrop>& Backdrops)
		{
			constexpr int32 MaxNamed = 8;
			TArray<FString> Lines;
			for (int32 i = 0; i < FMath::Min(MaxNamed, Backdrops.Num()); ++i)
			{
				const FLightingBackdrop& B = Backdrops[i];
				Lines.Add(FString::Printf(TEXT("%s [%s, mesh %s, material %s, %s: %s]"),
					*B.ActorLabel, *B.ComponentPath, *B.MeshName, *B.MaterialName, *B.Reason,
					B.bCastsShadow && B.bInDistanceFieldLighting ? TEXT("shadows and distance field")
						: B.bCastsShadow ? TEXT("shadows") : TEXT("distance field")));
			}
			if (Backdrops.Num() > MaxNamed)
			{
				Lines.Add(FString::Printf(TEXT("and %d more"), Backdrops.Num() - MaxNamed));
			}
			return FString::Join(Lines, TEXT("; "));
		}

		static void AuditUnlitBackdropsForShadowAndDfao(
			AActor* TargetActor,
			const FVector& SubjectCenter,
			float SubjectSpanCm,
			FLumenLookdevReport& Report)
		{
			if (!TargetActor || !TargetActor->GetWorld()) return;
			const double MaxSearchDistCm = FMath::Max(static_cast<double>(SubjectSpanCm) * 15.0, 5000.0);

			auto InspectStaticMeshComp = [&](UStaticMeshComponent* SMC, bool bIsOnTargetActor)
			{
				if (!SMC || !SMC->GetStaticMesh() || !SMC->IsRegistered() || !SMC->IsVisible() || SMC->bHiddenInGame || SMC->IsEditorOnly()) return;
				if (SMC->ComponentHasTag(TEXT("ADO_Ignore"))) return;

				if (!bIsOnTargetActor)
				{
					const FBox CompBox = SMC->CalcBounds(SMC->GetComponentTransform()).GetBox();
					if (CompBox.IsValid && FVector::Distance(SubjectCenter, CompBox.GetCenter()) > MaxSearchDistCm)
					{
						return;
					}
				}

				FLightingBackdrop Backdrop;
				if (FindLightingBackdrop(SMC, Backdrop))
				{
					Report.ShadowCastingBackdropCount += Backdrop.bCastsShadow ? 1 : 0;
					Report.DistanceFieldBackdropCount += Backdrop.bInDistanceFieldLighting ? 1 : 0;
					Report.Backdrops.Add(MoveTemp(Backdrop));
				}
			};

			TSet<UStaticMeshComponent*> Inspected;
			TArray<AActor*> TargetHierarchyActors;
			TargetHierarchyActors.Add(TargetActor);
			TargetActor->GetAttachedActors(TargetHierarchyActors, /*bResetArray=*/false, /*bRecursivelyIncludeAttachedActors=*/true);
			TSet<AActor*> TargetActorSet;
			for (AActor* TAct : TargetHierarchyActors)
			{
				if (!TAct) continue;
				if (TAct != TargetActor)
				{
					if (TAct->IsHidden()) continue;
#if WITH_EDITOR
					if (TAct->IsHiddenEd()) continue;
#endif
				}
				TargetActorSet.Add(TAct);
				TArray<UStaticMeshComponent*> TargetStaticComps;
				TAct->GetComponents<UStaticMeshComponent>(TargetStaticComps);
				for (UStaticMeshComponent* SMC : TargetStaticComps)
				{
					if (SMC && !Inspected.Contains(SMC))
					{
						Inspected.Add(SMC);
						InspectStaticMeshComp(SMC, true);
					}
				}
			}

			for (TActorIterator<AActor> It(TargetActor->GetWorld()); It; ++It)
			{
				AActor* Other = *It;
				if (!Other || TargetActorSet.Contains(Other) || Other->IsHidden()) continue;
#if WITH_EDITOR
				if (Other->IsHiddenEd()) continue;
#endif
				TArray<UStaticMeshComponent*> OtherComps;
				Other->GetComponents<UStaticMeshComponent>(OtherComps);
				for (UStaticMeshComponent* SMC : OtherComps)
				{
					if (SMC && !Inspected.Contains(SMC))
					{
						Inspected.Add(SMC);
						InspectStaticMeshComp(SMC, false);
					}
				}
			}
		}
	} // namespace LumenLookdevDetail

	FLumenLookdevReport RunLumenLookdevDataOptics(
		AActor* TargetActor,
		int32 Resolution,
		float MaxAllowedCoalRatio,
		float MaxAllowedSnowRatio,
		float MaxAllowedHdrClipRatio,
		float MaxAllowedGrazingGlareRatio,
		const FString& OptionalDiagnosticStripPngPath,
		float MaxAllowedCrushedBlackRatio,
		float MaxAllowedNegativeNoVRatio,
		float MaxAllowedSubGeoBlackSpotRatio)
	{
		FLumenLookdevReport Report;
		if (!TargetActor || !TargetActor->GetWorld())
		{
			Report.SummaryLog = TEXT("[AgentDataOptics — LumenLookdev] Failed: TargetActor or World is null.");
			return Report;
		}

		Report.TargetName = TargetActor->GetName();
		const int32 SafeRes = FMath::Clamp(Resolution, 128, 1024);

		TArray<UPrimitiveComponent*> Comps;
		TArray<UPrimitiveComponent*> RawPrims;
		CollectActorHierarchyPrimitiveComponents(TargetActor, RawPrims, /*bIncludeAttachedChildActors=*/true);
		FBox Bounds(ForceInit);
		for (UPrimitiveComponent* P : RawPrims)
		{
			if (!P || !P->IsVisible() || !P->IsRegistered() || P->bHiddenInGame || P->IsEditorOnly()) continue;
			if (Cast<UShapeComponent>(P) != nullptr) continue;
			if (P->ComponentHasTag(TEXT("ADO_Ignore")) || P->ComponentHasTag(TEXT("PP_Internal_IKRetargetSource"))) continue;
			Comps.Add(P);
			const FBoxSphereBounds BSB = P->CalcBounds(P->GetComponentTransform());
			if (BSB.SphereRadius > KINDA_SMALL_NUMBER && !BSB.Origin.ContainsNaN() && !BSB.BoxExtent.ContainsNaN())
			{
				Bounds += BSB.GetBox();
			}
		}
		if (Comps.Num() == 0)
		{
			Report.FailureCode = TEXT("LUMEN_NO_FOREGROUND_PIXELS");
			Report.SummaryLog = TEXT("[AgentDataOptics — LumenLookdev] Failed: Actor has no visible primitive components.");
			return Report;
		}

		SortComponentsBodyFaceFirst(Comps);

		FCaptureSession Session(TargetActor->GetWorld(), SafeRes);
		Session.ConfigureLookdevLightingFromProjectSettings();
		Report.bUsedHardwareRhi = Session.HasHardwareRhi();
		Session.PrepareFrameForComponents(Comps);

		// Check all components AFTER PrepareFrameForComponents (which synchronously finishes pending material shaders),
		// verifying runtime shader-map completeness on hardware RHI so broken/uncompiled fallback materials never slip through!
		for (UPrimitiveComponent* P : Comps)
		{
			if (CheckComponentHasFallbackOrInvalidMaterial(P, Session.HasHardwareRhi()))
			{
				Report.bFallbackMaterialDetected = true;
			}
		}

		// Build per-component bounds using extracted finite geometry when available, keeping non-FX CalcBounds
		// fallback (Groom/ISM/procedural meshes) while preventing huge fixed particle cubes (e.g. +-350 cm Cascade/Niagara)
		// from zooming out solid-mesh character lookdev framing.
		TArray<const FActualGpuMeshReadbackData*> Geoms;
		TArray<const FActualGpuMeshReadbackData*> TranslucentGeoms;
		FBox CombinedNonFxBounds(ForceInit);
		FBox CombinedFxBounds(ForceInit);
		for (UPrimitiveComponent* P : Comps)
		{
			if (const FActualGpuMeshReadbackData* G = Session.GetOrReadGeometry(P))
			{
				Geoms.Add(G);
				// Gate software depth-proxy strictly on PURELY translucent components (matching ADO_MultiComponent) so
				// mixed opaque+translucent assets (e.g. MetaHuman Head with opaque skin + translucent eye shell/tearline)
				// never z-fight opaque GPU G-Buffer normals or mask UE-350323 checks!
				if (IsComponentPurelyTranslucentMaterial(P) && G->Indices.Num() >= 3)
				{
					TranslucentGeoms.Add(G);
				}
				FBox CompGeomBounds(ForceInit);
				for (int32 vi = 0; vi < G->WorldPositions.Num(); ++vi)
				{
					if (G->ValidSectionVertexMask.IsValidIndex(vi) && !G->ValidSectionVertexMask[vi]) continue;
					const FVector& WP = G->WorldPositions[vi];
					if (!WP.ContainsNaN()) CompGeomBounds += WP;
				}
				if (CompGeomBounds.IsValid)
				{
					CombinedNonFxBounds += CompGeomBounds;
					continue;
				}
			}
			const FBoxSphereBounds FallbackBSB = P->CalcBounds(P->GetComponentTransform());
			const FBox FallbackB = FallbackBSB.GetBox();
			if (FallbackBSB.SphereRadius > KINDA_SMALL_NUMBER && FallbackB.IsValid && !FallbackB.Min.ContainsNaN() && !FallbackB.Max.ContainsNaN())
			{
				const FString ClsName = P->GetClass()->GetName();
				const bool bIsFxComp = ClsName.Contains(TEXT("ParticleSystemComponent")) || ClsName.Contains(TEXT("NiagaraComponent"));
				if (bIsFxComp)
				{
					CombinedFxBounds += FallbackB;
				}
				else
				{
					CombinedNonFxBounds += FallbackB;
				}
			}
		}
		if (CombinedNonFxBounds.IsValid)
		{
			Bounds = CombinedNonFxBounds;
		}
		else if (CombinedFxBounds.IsValid)
		{
			Bounds = CombinedFxBounds;
		}

		const FVector Center = Bounds.IsValid ? Bounds.GetCenter() : TargetActor->GetActorLocation();
		const float Span = Bounds.IsValid ? FMath::Max(static_cast<float>(Bounds.GetSize().GetMax()), 25.0f) : 100.0f;
		const float MaxFgDepth = Span * 6.0f;

		// Audit TargetActor and nearby scene for unlit/image-plane backdrops casting shadow or DFAO (UE 5.9 Known Issue #5)
		LumenLookdevDetail::AuditUnlitBackdropsForShadowAndDfao(TargetActor, Center, Span, Report);

		// 4-angle polar-included orbit oriented to the actor's intrinsic frame (tracks rotated props and Mixamo/Blender
		// -Y/+X rigs while matching world (0, +Y, +Z) identically on identity-transform assets):
		// 0 deg Front Key, 120 deg 3/4 Rim, 240 deg Rear Shadow, Overhead (-65 deg pitch).
		const FIntrinsicCharacterFrame LookdevFrame = DeriveActorLookdevFrame(TargetActor);
		const FVector OrbitFwd = LookdevFrame.FwdAxis;
		const FVector OrbitLeft = LookdevFrame.LeftAxis;
		const FVector OrbitUp = LookdevFrame.UpAxis;
		auto OrbitCamLoc = [&](double AzimuthDeg, double HorzScale, double UpScale) -> FVector
		{
			const double Rad = FMath::DegreesToRadians(AzimuthDeg);
			return Center +
				(OrbitLeft * FMath::Sin(Rad) + OrbitFwd * FMath::Cos(Rad)) * (static_cast<double>(Span) * HorzScale) +
				OrbitUp * (static_cast<double>(Span) * UpScale);
		};
		struct FLookdevViewSpec
		{
			const TCHAR* Name;
			FVector CamLoc;
			FVector UpHint;
		};
		const FLookdevViewSpec Views[4] = {
			{ TEXT("Front_0deg"),     OrbitCamLoc(0.0,   2.2,  0.25), OrbitUp },
			{ TEXT("Rim_120deg"),     OrbitCamLoc(120.0, 2.2,  0.25), OrbitUp },
			{ TEXT("Shadow_240deg"),  OrbitCamLoc(240.0, 2.2,  0.25), OrbitUp },
			{ TEXT("Overhead_65deg"), OrbitCamLoc(0.0,   0.93, 2.00), -OrbitFwd },
		};

		// Warm up Virtual Textures (e.g. MetaHuman *_VT skin/clothing) before View 0 so cold VT mips never read greyscale
		if (Session.HasHardwareRhi())
		{
			const FVector WarmLook = (Center - Views[0].CamLoc).GetSafeNormal();
			const FRotator WarmRot = FRotationMatrix::MakeFromXZ(WarmLook, Views[0].UpHint).Rotator();
			Session.WarmupVirtualTextures(Comps, Views[0].CamLoc, WarmRot, /*bOrthographic=*/false, 35.0f, 6);
		}

		FAovFrame StripAov;
		FAovFrame WorstAov;
		int32 StripViewIdx = INDEX_NONE;
		int32 WorstViewIdx = 0;
		float WorstViewScore = -1.0f;
		int32 TotalFgCount = 0;
		int32 TotalOpaqueFgCount = 0;
		double BaseLumWeightedSum = 0.0;
		TArray<float> AllHdrLums;

		int32 CaptureFailureCount = 0;
		for (int32 v = 0; v < 4; ++v)
		{
			const FVector CamLoc = Views[v].CamLoc;
			const FVector LookDir = (Center - CamLoc).GetSafeNormal();
			const FRotator CamRot = FRotationMatrix::MakeFromXZ(LookDir, Views[v].UpHint).Rotator();
			const FRotationMatrix CamBasis(CamRot);
			const FVector CamFwd = CamBasis.GetScaledAxis(EAxis::X);
			const FVector CamRight = CamBasis.GetScaledAxis(EAxis::Y);
			const FVector CamUp = CamBasis.GetScaledAxis(EAxis::Z);
			const double TanHalfFov = FMath::Tan(FMath::DegreesToRadians(35.0 * 0.5));

			FAovFrame Aov;
			TBitArray<> FilledTranslucentMask;
			bool bCapturedView = false;
			if (Session.HasHardwareRhi())
			{
				bCapturedView = Session.CaptureAovFrame(Comps, CamLoc, CamRot, /*bOrtho=*/false, 35.0f, /*bBase=*/true, /*bHdr=*/true, Aov);
				// Translucent/glass/sheer hero props write live GPU HdrColorPixels but skip UE 5.9 SCS_SceneDepth;
				// merge software depth+geometric normals ONLY for translucent coverage while preserving live GPU HDR!
				if (bCapturedView && TranslucentGeoms.Num() > 0)
				{
					MergeSoftwareTranslucentIntoAovFrame(
						Aov,
						TranslucentGeoms,
						CamLoc,
						CamRot,
						/*bOrthographic=*/false,
						35.0f,
						SafeRes,
						MaxFgDepth,
						/*bPreserveExistingHdr=*/true,
						&FilledTranslucentMask);
				}
			}
			else
			{
				FCaptureSession::SoftwareRasterizeAovFrame(Geoms, CamLoc, CamRot, /*bOrtho=*/false, 35.0f, SafeRes, Aov);
				bCapturedView = (Aov.Width > 0 && Aov.Height > 0 && Aov.DepthPixels.Num() == Aov.Width * Aov.Height);
			}
			if (!bCapturedView)
			{
				++CaptureFailureCount;
				continue;
			}

			const int32 NumPx = Aov.Width * Aov.Height;
			TArray<bool> IsFg;
			IsFg.Init(false, NumPx);
			TArray<bool> IsOpaqueFg;
			IsOpaqueFg.Init(false, NumPx);

			int32 ViewFgCount = 0;
			int32 ViewOpaqueFgCount = 0;
			int32 ViewNanCount = 0;
			int32 ViewInfClipCount = 0;
			int32 CrushedCount = 0;
			int32 GrazingCount = 0;
			int32 GrazingGlareCount = 0;
			int32 InteriorPixelCount = 0;
			int32 NegativeNoVCount = 0;
			int32 SubGeoBlackSpotCount = 0;

			auto ReconstructWorldPosFromViewDepth = [&](int32 PxCoord, int32 PyCoord, float DepthVal) -> FVector
			{
				const double U = ((static_cast<double>(PxCoord) + 0.5) / static_cast<double>(Aov.Width)) * 2.0 - 1.0;
				const double V = 1.0 - ((static_cast<double>(PyCoord) + 0.5) / static_cast<double>(Aov.Height)) * 2.0;
				return CamLoc + static_cast<double>(DepthVal) * (CamFwd + CamRight * (U * TanHalfFov) + CamUp * (V * TanHalfFov));
			};

			for (int32 i = 0; i < NumPx; ++i)
			{
				const float D = Aov.DepthPixels.IsValidIndex(i) ? Aov.DepthPixels[i].R : 0.0f;
				if (!FMath::IsFinite(D) || D <= 0.5f || D >= MaxFgDepth) continue;
				const bool bIsTranslucentProxyPx = (FilledTranslucentMask.IsValidIndex(i) && FilledTranslucentMask[i]);
				IsFg[i] = true;
				++ViewFgCount;
				if (!bIsTranslucentProxyPx)
				{
					IsOpaqueFg[i] = true;
					++ViewOpaqueFgCount;
				}

				bool bBaseFinite = true;
				if (Aov.BaseColorPixels.IsValidIndex(i))
				{
					const FLinearColor& Bc = Aov.BaseColorPixels[i];
					if (!FMath::IsFinite(Bc.R) || !FMath::IsFinite(Bc.G) || !FMath::IsFinite(Bc.B))
					{
						bBaseFinite = false;
						++Report.NanOrInfPixelCount;
						++ViewNanCount;
					}
				}
				bool bHdrFinite = true;
				bool bHdrPositiveInf = false;
				if (Aov.HdrColorPixels.IsValidIndex(i))
				{
					const FLinearColor& Hc = Aov.HdrColorPixels[i];
					if (!FMath::IsFinite(Hc.R) || !FMath::IsFinite(Hc.G) || !FMath::IsFinite(Hc.B))
					{
						bHdrFinite = false;
						if (bBaseFinite)
						{
							++Report.NanOrInfPixelCount;
							++ViewNanCount;
						}
						if ((!FMath::IsNaN(Hc.R) && Hc.R > 0.0f && !FMath::IsFinite(Hc.R)) ||
							(!FMath::IsNaN(Hc.G) && Hc.G > 0.0f && !FMath::IsFinite(Hc.G)) ||
							(!FMath::IsNaN(Hc.B) && Hc.B > 0.0f && !FMath::IsFinite(Hc.B)))
						{
							bHdrPositiveInf = true;
							++ViewInfClipCount;
						}
					}
				}

				const float BaseLum = (bBaseFinite && Aov.BaseColorPixels.IsValidIndex(i)) ? LinearLuminance(Aov.BaseColorPixels[i]) : 0.25f;
				const float HdrLum = (bHdrFinite && Aov.HdrColorPixels.IsValidIndex(i)) ? LinearLuminance(Aov.HdrColorPixels[i]) : BaseLum;
				if (bHdrFinite && FMath::IsFinite(HdrLum))
				{
					AllHdrLums.Add(HdrLum);
					if (HdrLum < 0.005f) ++CrushedCount;
				}
				if (Aov.NormalPixels.IsValidIndex(i))
				{
					const FVector N(Aov.NormalPixels[i].R, Aov.NormalPixels[i].G, Aov.NormalPixels[i].B);
					const double NLen = N.Size();
					if (FMath::IsFinite(NLen) && NLen > 0.1)
					{
						const FVector NUnit = N / NLen;
						// True per-pixel perspective ray direction across the 35-deg frustum
						const int32 Px = i % Aov.Width;
						const int32 Py = i / Aov.Width;
						const double UNdc = ((static_cast<double>(Px) + 0.5) / static_cast<double>(Aov.Width)) * 2.0 - 1.0;
						const double VNdc = 1.0 - ((static_cast<double>(Py) + 0.5) / static_cast<double>(Aov.Height)) * 2.0;
						const FVector PixelRayDir = (CamFwd + CamRight * (UNdc * TanHalfFov) + CamUp * (VNdc * TanHalfFov)).GetSafeNormal();
						const double SignedNdotV = FVector::DotProduct(NUnit, -PixelRayDir);
						const double NdotV = FMath::Abs(SignedNdotV);
						if (NdotV < 0.35)
						{
							++GrazingCount;
							// On translucent proxy pixels, BaseColor is synthetic neutral grey (SCS_BaseColor skips translucent);
							// evaluate grazing glare directly against linear HDR threshold instead of synthetic BaseLum * 3.5.
							const float GlareThresh = bIsTranslucentProxyPx ? 1.5f : FMath::Max(BaseLum * 3.5f, 0.85f);
							if (bHdrPositiveInf || (bHdrFinite && HdrLum > GlareThresh))
							{
								++GrazingGlareCount;
							}
						}

						// Interior non-silhouette normal-vs-depth consistency check (UE-350323 reflection black-spot detector).
						// Skip translucent depth-proxy pixels (which carry software geometric normals, not opaque G-Buffer normals).
						if (!bIsTranslucentProxyPx && Px > 0 && Px + 1 < Aov.Width && Py > 0 && Py + 1 < Aov.Height)
						{
							const float DL = Aov.DepthPixels[i - 1].R;
							const float DR = Aov.DepthPixels[i + 1].R;
							const float DU = Aov.DepthPixels[i - Aov.Width].R;
							const float DD = Aov.DepthPixels[i + Aov.Width].R;
							// Exclude silhouette depth discontinuities (> 5% relative jump) so thin edges never false-positive
							const float MaxNbJump = FMath::Max(D * 0.05f, 0.5f);
							if (FMath::IsFinite(DL) && FMath::IsFinite(DR) && FMath::IsFinite(DU) && FMath::IsFinite(DD) &&
								DL > 0.5f && DR > 0.5f && DU > 0.5f && DD > 0.5f &&
								DL < MaxFgDepth && DR < MaxFgDepth && DU < MaxFgDepth && DD < MaxFgDepth &&
								FMath::Abs(DL - D) < MaxNbJump && FMath::Abs(DR - D) < MaxNbJump &&
								FMath::Abs(DU - D) < MaxNbJump && FMath::Abs(DD - D) < MaxNbJump)
							{
								++InteriorPixelCount;
								// 1.1 deg epsilon (-0.02) ignores benign low-poly smooth vertex normal overshoot at grazing limbs
								if (SignedNdotV < -0.02)
								{
									++NegativeNoVCount;
								}
								if (bHdrFinite && HdrLum < 0.015f)
								{
									const FVector PL = ReconstructWorldPosFromViewDepth(Px - 1, Py, DL);
									const FVector PR = ReconstructWorldPosFromViewDepth(Px + 1, Py, DR);
									const FVector PU = ReconstructWorldPosFromViewDepth(Px, Py - 1, DU);
									const FVector PD = ReconstructWorldPosFromViewDepth(Px, Py + 1, DD);
									FVector GeoN = FVector::CrossProduct(PU - PD, PR - PL);
									if (GeoN.Normalize(1e-6))
									{
										if (FVector::DotProduct(GeoN, -PixelRayDir) < 0.0)
										{
											GeoN = -GeoN;
										}
										const FVector ReflDir = PixelRayDir - 2.0 * FVector::DotProduct(PixelRayDir, NUnit) * NUnit;
										if (FVector::DotProduct(ReflDir, GeoN) < -0.05)
										{
											++SubGeoBlackSpotCount;
										}
									}
								}
							}
						}
					}
				}
			}

			// Evaluate BaseColor albedo metrics (MeanLum/Coal/Snow/Checkerboard) strictly on opaque G-Buffer pixels
			// so synthetic neutral-grey translucent proxy BaseColor never fabricates albedo luminance or dilutes coal/snow!
			// Evaluate HDR clipping across ALL foreground pixels (including live GPU translucent HDR).
			const FBaseColorStats HdrAllStats = EvaluateBaseColorAndHdrOptics(Aov.BaseColorPixels, Aov.HdrColorPixels, IsFg, Aov.Width, Aov.Height, nullptr);
			const FBaseColorStats OpaqueBaseStats = (ViewOpaqueFgCount > 0)
				? ((ViewOpaqueFgCount == ViewFgCount) ? HdrAllStats : EvaluateBaseColorAndHdrOptics(Aov.BaseColorPixels, Aov.HdrColorPixels, IsOpaqueFg, Aov.Width, Aov.Height, nullptr))
				: FBaseColorStats();
			TotalFgCount += ViewFgCount;
			TotalOpaqueFgCount += ViewOpaqueFgCount;
			if (ViewOpaqueFgCount > 0)
			{
				BaseLumWeightedSum += static_cast<double>(OpaqueBaseStats.MeanLuminance) * static_cast<double>(ViewOpaqueFgCount);
				Report.DarkCoalRatio = FMath::Max(Report.DarkCoalRatio, OpaqueBaseStats.DarkCoalRatio);
				Report.BlownSnowRatio = FMath::Max(Report.BlownSnowRatio, OpaqueBaseStats.BlownWhiteRatio);
				Report.CheckerboardScore = FMath::Max(Report.CheckerboardScore, OpaqueBaseStats.CheckerboardScore);
				Report.bFallbackMaterialDetected = Report.bFallbackMaterialDetected || OpaqueBaseStats.bFallbackDetected;
			}
			const float ViewInfClipRatio = (ViewFgCount > 0) ? (static_cast<float>(ViewInfClipCount) / static_cast<float>(ViewFgCount)) : 0.0f;
			Report.HdrClippedHighlightRatio = FMath::Max(Report.HdrClippedHighlightRatio, FMath::Max(HdrAllStats.HdrClippedRatio, ViewInfClipRatio));
			const float ViewCrushed = (ViewFgCount > 0) ? static_cast<float>(CrushedCount) / static_cast<float>(ViewFgCount) : 0.0f;
			const float ViewGlare = (GrazingCount > 0) ? static_cast<float>(GrazingGlareCount) / static_cast<float>(GrazingCount) : 0.0f;
			const float ViewNegNoV = (InteriorPixelCount > 0) ? static_cast<float>(NegativeNoVCount) / static_cast<float>(InteriorPixelCount) : 0.0f;
			const float ViewSubGeoBlack = (InteriorPixelCount > 0) ? static_cast<float>(SubGeoBlackSpotCount) / static_cast<float>(InteriorPixelCount) : 0.0f;
			Report.CrushedBlackRatio = FMath::Max(Report.CrushedBlackRatio, ViewCrushed);
			Report.GrazingFresnelGlareRatio = FMath::Max(Report.GrazingFresnelGlareRatio, ViewGlare);
			Report.NegativeNoVRatio = FMath::Max(Report.NegativeNoVRatio, ViewNegNoV);
			Report.SubGeometricReflectionBlackSpotRatio = FMath::Max(Report.SubGeometricReflectionBlackSpotRatio, ViewSubGeoBlack);
			++Report.EvaluatedViewCount;

			const float ViewScore = ViewGlare * 2.0f + HdrAllStats.HdrClippedRatio * 3.0f + ViewInfClipRatio * 3.0f +
				(MaxAllowedCrushedBlackRatio < 1.0f ? ViewCrushed * 3.0f : 0.0f) +
				(MaxAllowedNegativeNoVRatio < 1.0f ? ViewNegNoV * 4.0f : 0.0f) +
				(MaxAllowedSubGeoBlackSpotRatio < 1.0f ? ViewSubGeoBlack * 4.0f : 0.0f) +
				OpaqueBaseStats.DarkCoalRatio + OpaqueBaseStats.BlownWhiteRatio +
				(OpaqueBaseStats.bFallbackDetected ? 10.0f : 0.0f) + (ViewNanCount > 0 ? (20.0f + static_cast<float>(ViewNanCount) * 0.01f) : 0.0f);
			if (StripAov.Width == 0)
			{
				StripAov = Aov;
				StripViewIdx = v;
			}
			if (ViewScore > WorstViewScore)
			{
				WorstViewScore = ViewScore;
				WorstViewIdx = v;
				Report.WorstViewName = Views[v].Name;
				if (v != StripViewIdx)
				{
					WorstAov = MoveTemp(Aov);
				}
			}
		}

		Report.ForegroundPixelCount = TotalFgCount;
		Report.MeanBaseColorLuminance = (TotalOpaqueFgCount > 0) ? static_cast<float>(BaseLumWeightedSum / static_cast<double>(TotalOpaqueFgCount)) : 0.0f;

		if (AllHdrLums.Num() >= 10)
		{
			AllHdrLums.Sort();
			const float P05 = FMath::Max(AllHdrLums[AllHdrLums.Num() / 20], 1e-4f);
			const float P95 = FMath::Max(AllHdrLums[(AllHdrLums.Num() * 95) / 100], P05);
			Report.EstimatedDynamicRangeStops = FMath::Log2(P95 / P05);
		}

		Report.bDetectedNanOrInfFireflies = (Report.NanOrInfPixelCount > 0);
		Report.bDetectedCoalAlbedoTrap = (Report.bUsedHardwareRhi && Report.DarkCoalRatio > MaxAllowedCoalRatio);
		Report.bDetectedSnowAlbedoTrap = (Report.bUsedHardwareRhi && Report.BlownSnowRatio > MaxAllowedSnowRatio);
		Report.bDetectedHdrClipping = (Report.bUsedHardwareRhi && Report.HdrClippedHighlightRatio > MaxAllowedHdrClipRatio);
		Report.bDetectedGrazingFresnelGlare = (Report.bUsedHardwareRhi && Report.GrazingFresnelGlareRatio > MaxAllowedGrazingGlareRatio);
		Report.bDetectedCrushedShadows = (MaxAllowedCrushedBlackRatio < 1.0f && Report.bUsedHardwareRhi && Report.CrushedBlackRatio > MaxAllowedCrushedBlackRatio);
		Report.bDetectedNegativeNoVReflectionRisk = (MaxAllowedNegativeNoVRatio < 1.0f && Report.bUsedHardwareRhi && Report.NegativeNoVRatio > MaxAllowedNegativeNoVRatio);
		Report.bDetectedSubGeometricReflectionBlackSpots = (MaxAllowedSubGeoBlackSpotRatio < 1.0f && Report.bUsedHardwareRhi && Report.SubGeometricReflectionBlackSpotRatio > MaxAllowedSubGeoBlackSpotRatio);

		if (CaptureFailureCount > 0 || Report.EvaluatedViewCount < 4) Report.FailureCode = TEXT("LUMEN_CAPTURE_FAILED");
		else if (Report.bDetectedNanOrInfFireflies) Report.FailureCode = TEXT("LUMEN_NAN_OR_INF_FIREFLIES");
		else if (Report.bFallbackMaterialDetected) Report.FailureCode = TEXT("WORLD_GRID_FALLBACK_MATERIAL");
		else if (Report.ShadowCastingBackdropCount > 0) Report.FailureCode = TEXT("LOOKDEV_UNLIT_BACKDROP_CASTS_SHADOW");
		else if (Report.DistanceFieldBackdropCount > 0) Report.FailureCode = TEXT("LOOKDEV_UNLIT_BACKDROP_IN_DISTANCE_FIELD");
		else if (Report.bDetectedCrushedShadows) Report.FailureCode = TEXT("LUMEN_CRUSHED_SHADOWS_DARKENING");
		else if (Report.bDetectedNegativeNoVReflectionRisk) Report.FailureCode = TEXT("LUMEN_REFLECTION_NEGATIVE_NOV_NAN_RISK");
		else if (Report.bDetectedSubGeometricReflectionBlackSpots) Report.FailureCode = TEXT("LUMEN_REFLECTION_SUBGEOMETRIC_BLACK_SPOTS");
		else if (Report.bDetectedGrazingFresnelGlare) Report.FailureCode = TEXT("LUMEN_GRAZING_FRESNEL_GLARE");
		else if (Report.bDetectedHdrClipping) Report.FailureCode = TEXT("LUMEN_HDR_HIGHLIGHT_CLIPPING");
		else if (Report.bDetectedCoalAlbedoTrap) Report.FailureCode = TEXT("LUMEN_COAL_ALBEDO_TRAP");
		else if (Report.bDetectedSnowAlbedoTrap) Report.FailureCode = TEXT("LUMEN_SNOW_ALBEDO_TRAP");
		else if (TotalFgCount == 0) Report.FailureCode = TEXT("LUMEN_NO_FOREGROUND_PIXELS");

		Report.bPassed = (Report.EvaluatedViewCount == 4 && TotalFgCount > 0 && Report.FailureCode.IsEmpty());

		if (!OptionalDiagnosticStripPngPath.IsEmpty())
		{
			if (StripAov.Width > 0)
			{
				const FString Footer = FString::Printf(
					TEXT("LUMEN LOOKDEV (%dV, WORST=%s): %s | LUM=%.2f COAL=%.1f%% SNOW=%.1f%% CLIP=%.1f%% GLARE=%.1f%% NAN=%d DR=%.1fEV"),
					Report.EvaluatedViewCount, *Report.WorstViewName, Report.bPassed ? TEXT("PASS") : *Report.FailureCode,
					Report.MeanBaseColorLuminance, Report.DarkCoalRatio * 100.0f, Report.BlownSnowRatio * 100.0f,
					Report.HdrClippedHighlightRatio * 100.0f, Report.GrazingFresnelGlareRatio * 100.0f,
					Report.NanOrInfPixelCount, Report.EstimatedDynamicRangeStops);
				if (ComposeDiagnosticStripPng(
					OptionalDiagnosticStripPngPath, StripAov, Geoms.Num() > 0 ? Geoms[0] : nullptr,
					nullptr, nullptr, nullptr, nullptr, Report.bFallbackMaterialDetected, Footer))
				{
					Report.DiagnosticStripPngPath = FPaths::ConvertRelativePathToFull(OptionalDiagnosticStripPngPath);
				}
			}

			if (!Report.bPassed && WorstViewIdx != StripViewIdx && WorstAov.Width > 0)
			{
				const FString BaseDir = FPaths::GetPath(OptionalDiagnosticStripPngPath);
				const FString BaseStem = FPaths::GetBaseFilename(OptionalDiagnosticStripPngPath);
				const FString WorstPngPath = FPaths::Combine(BaseDir, FString::Printf(TEXT("%s_worst_%s.png"), *BaseStem, *Report.WorstViewName));
				const FString WorstFooter = FString::Printf(
					TEXT("LUMEN WORST VIEW [%s]: %s | GLARE=%.1f%% CLIP=%.1f%% COAL=%.1f%% SNOW=%.1f%%"),
					*Report.WorstViewName, *Report.FailureCode,
					Report.GrazingFresnelGlareRatio * 100.0f, Report.HdrClippedHighlightRatio * 100.0f,
					Report.DarkCoalRatio * 100.0f, Report.BlownSnowRatio * 100.0f);
				if (ComposeDiagnosticStripPng(
					WorstPngPath, WorstAov, Geoms.Num() > 0 ? Geoms[0] : nullptr,
					nullptr, nullptr, nullptr, nullptr, Report.bFallbackMaterialDetected, WorstFooter))
				{
					Report.WorstViewStripPngPath = FPaths::ConvertRelativePathToFull(WorstPngPath);
				}
			}
		}

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — LumenLookdev] %s (%s, %d views, Worst=%s, RHI=%s, FgPx=%d) | Lum=%.2f Coal=%.1f%% Snow=%.1f%% Crushed=%.1f%% NegNoV=%.1f%% SubGeoBlk=%.1f%% HdrClip=%.1f%% GrazingGlare=%.1f%% NanPx=%d BackdropsShadow=%d BackdropsDistField=%d DR=%.1fEV"),
			*Report.TargetName, Report.bPassed ? TEXT("PASS") : *Report.FailureCode,
			Report.EvaluatedViewCount, *Report.WorstViewName, Report.bUsedHardwareRhi ? TEXT("GPU") : TEXT("CPU"), TotalFgCount,
			Report.MeanBaseColorLuminance, Report.DarkCoalRatio * 100.0f, Report.BlownSnowRatio * 100.0f,
			Report.CrushedBlackRatio * 100.0f, Report.NegativeNoVRatio * 100.0f, Report.SubGeometricReflectionBlackSpotRatio * 100.0f,
			Report.HdrClippedHighlightRatio * 100.0f, Report.GrazingFresnelGlareRatio * 100.0f,
			Report.NanOrInfPixelCount, Report.ShadowCastingBackdropCount, Report.DistanceFieldBackdropCount, Report.EstimatedDynamicRangeStops);
		if (Report.Backdrops.Num() > 0)
		{
			Report.SummaryLog += TEXT(" | Backdrops: ") + LumenLookdevDetail::DescribeBackdrops(Report.Backdrops);
		}

		return Report;
	}

	namespace LumenHazardsDetail
	{
#if WITH_EDITOR
		static const TCHAR* CpdWorkaroundNodeDesc = TEXT("ADO_Workaround_UE313528_DisableLumenCardSharingForCPD");
#endif

		static int32 GetCVarIntOrDefault(const TCHAR* Name, int32 DefaultVal)
		{
			const IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name);
			return Var ? Var->GetInt() : DefaultVal;
		}

		static float GetCVarFloatOrDefault(const TCHAR* Name, float DefaultVal)
		{
			const IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name);
			return Var ? Var->GetFloat() : DefaultVal;
		}

		static UWorld* ResolveTargetWorld(UObject* Target)
		{
			if (UWorld* W = Cast<UWorld>(Target)) return W;
			if (AActor* A = Cast<AActor>(Target)) return A->GetWorld();
			if (UActorComponent* C = Cast<UActorComponent>(Target)) return C->GetWorld();
#if WITH_EDITOR
			if (GEditor)
			{
				return GEditor->GetEditorWorldContext().World();
			}
#endif
			return nullptr;
		}

		static bool CachedDataUsesCustomPrimitiveData(const FMaterialCachedExpressionData& Data)
		{
			for (int32 Idx : Data.ScalarPrimitiveDataIndexValues)
			{
				if (Idx != INDEX_NONE) return true;
			}
			for (int32 Idx : Data.VectorPrimitiveDataIndexValues)
			{
				if (Idx != INDEX_NONE) return true;
			}
			return false;
		}

		static bool MaterialUsesCustomPrimitiveData(const UMaterialInterface* Mat)
		{
			if (!Mat) return false;
			if (CachedDataUsesCustomPrimitiveData(Mat->GetCachedExpressionData()))
			{
				return true;
			}
			if (const UMaterial* BaseMat = Mat->GetMaterial())
			{
				if (BaseMat != Mat && CachedDataUsesCustomPrimitiveData(BaseMat->GetCachedExpressionData()))
				{
					return true;
				}
#if WITH_EDITORONLY_DATA
				// UE 5.9 bug companion: UMaterialExpressionCurveAtlasRowParameter::GetParameterValue omits OutMeta.PrimitiveDataIndex.
				// Guard GetEditorOnlyData() != nullptr because UMaterial::GetExpressions() dereferences it unchecked (Material.cpp:1615).
				// Recurse into UMaterialExpressionMaterialFunctionCall and UMaterialExpressionMaterialAttributeLayers
				// (plus Mat->GetMaterialLayers for UMaterialInstance layer overrides) with a cycle guard.
				FMaterialLayersFunctions MatLayers;
				const bool bHasMatLayers = Mat->GetMaterialLayers(MatLayers);
				TSet<const UMaterialFunction*> VisitedFns;
				auto ScanFuncInterfaceForCurveAtlasCpd = [&](const UMaterialFunctionInterface* FnIface, auto& ScanExprsRef) -> bool
				{
					if (!FnIface) return false;
					const UMaterialFunction* BaseFn = FnIface->GetBaseFunction();
					if (!BaseFn || BaseFn->GetEditorOnlyData() == nullptr || VisitedFns.Contains(BaseFn)) return false;
					VisitedFns.Add(BaseFn);
					return ScanExprsRef(BaseFn->GetEditorOnlyData()->ExpressionCollection.Expressions, ScanExprsRef);
				};
				auto ScanMaterialLayersForCurveAtlasCpd = [&](const FMaterialLayersFunctions& LayersData, auto& ScanExprsRef) -> bool
				{
					for (int32 LayerIdx = 0; LayerIdx < LayersData.Layers.Num(); ++LayerIdx)
					{
						if (LayersData.EditorOnly.LayerStates.IsValidIndex(LayerIdx) && !LayersData.EditorOnly.LayerStates[LayerIdx])
						{
							continue;
						}
						if (ScanFuncInterfaceForCurveAtlasCpd(LayersData.Layers[LayerIdx], ScanExprsRef))
						{
							return true;
						}
						if (LayerIdx > 0 && LayersData.Blends.IsValidIndex(LayerIdx - 1))
						{
							if (ScanFuncInterfaceForCurveAtlasCpd(LayersData.Blends[LayerIdx - 1], ScanExprsRef))
							{
								return true;
							}
						}
					}
					return false;
				};
				auto ScanExprsForCurveAtlasCpd = [&](TConstArrayView<TObjectPtr<UMaterialExpression>> Exprs, auto& SelfRef) -> bool
				{
					for (const UMaterialExpression* Expr : Exprs)
					{
						if (!Expr) continue;
						if (const UMaterialExpressionCurveAtlasRowParameter* CurveParam = Cast<UMaterialExpressionCurveAtlasRowParameter>(Expr))
						{
							if (CurveParam->bUseCustomPrimitiveData)
							{
								return true;
							}
						}
						else if (const UMaterialExpressionMaterialFunctionCall* FnCall = Cast<UMaterialExpressionMaterialFunctionCall>(Expr))
						{
							if (ScanFuncInterfaceForCurveAtlasCpd(FnCall->MaterialFunction, SelfRef))
							{
								return true;
							}
						}
						else if (!bHasMatLayers)
						{
							// Only fall back to BaseMat's DefaultLayers when Mat->GetMaterialLayers() returned false
							// (e.g. uncompiled base UMaterial); otherwise MatLayers is the authoritative resolved stack.
							if (const UMaterialExpressionMaterialAttributeLayers* LayersExpr = Cast<UMaterialExpressionMaterialAttributeLayers>(Expr))
							{
								if (ScanMaterialLayersForCurveAtlasCpd(LayersExpr->DefaultLayers, SelfRef))
								{
									return true;
								}
							}
						}
					}
					return false;
				};
				if (bHasMatLayers && ScanMaterialLayersForCurveAtlasCpd(MatLayers, ScanExprsForCurveAtlasCpd))
				{
					return true;
				}
				if (BaseMat->GetEditorOnlyData() != nullptr &&
					ScanExprsForCurveAtlasCpd(BaseMat->GetExpressions(), ScanExprsForCurveAtlasCpd))
				{
					return true;
				}
#endif
			}
			return false;
		}

		static bool IsMaterialAffectedByCardSharingCpdBug(const UMaterialInterface* Mat)
		{
			if (!Mat) return false;
			if (Mat->IsCompatibleWithLumenCardSharing())
			{
				// Explicitly opted in by author
				return false;
			}
			if (!MaterialUsesCustomPrimitiveData(Mat))
			{
				return false;
			}
			// Match UE 5.9 NaniteResourcesHelper.h:266,304-308 auto-detection logic:
			// checks base UMaterial cached expression data for bHasPerInstanceRandom / bHasPerInstanceCustomData / bHasWorldPosition.
			const UMaterial* BaseMat = Mat->GetMaterial();
			const FMaterialCachedExpressionData& Cached = BaseMat ? BaseMat->GetCachedExpressionData() : Mat->GetCachedExpressionData();
			if (Cached.bHasPerInstanceRandom || Cached.bHasPerInstanceCustomData || Cached.bHasWorldPosition)
			{
				return false;
			}
			return true;
		}

		static bool IsPrimitiveNaniteEnabled(const UPrimitiveComponent* Prim)
		{
			if (GetCVarIntOrDefault(TEXT("r.Nanite"), 1) == 0 ||
				GetCVarIntOrDefault(TEXT("r.Nanite.ProjectEnabled"), 1) == 0)
			{
				return false;
			}
			if (const UStaticMeshComponent* SMC = Cast<UStaticMeshComponent>(Prim))
			{
				if (SMC->IsDisallowNanite() || SMC->IsForceDisableNanite())
				{
					return false;
				}
				if (const UStaticMesh* SM = SMC->GetStaticMesh())
				{
					return SM->IsNaniteEnabled();
				}
			}
			if (const USkinnedMeshComponent* SkC = Cast<USkinnedMeshComponent>(Prim))
			{
				if (GetCVarIntOrDefault(TEXT("r.Nanite.AllowSkinnedMeshes"), 1) == 0 ||
					GetCVarIntOrDefault(TEXT("r.SkinnedMesh.RenderNanite"), 1) == 0)
				{
					return false;
				}
				if (SkC->IsDisallowNanite() || SkC->IsForceDisableNanite())
				{
					return false;
				}
				if (const USkeletalMesh* SkM = Cast<USkeletalMesh>(SkC->GetSkinnedAsset()))
				{
					return SkM->IsNaniteEnabled();
				}
			}
			return false;
		}

		static bool IsSkyOrBackdropDomeName(const FString& Name)
		{
			return LumenLookdevDetail::IsBackdropNameMatch(Name) ||
				Name.Contains(TEXT("SkySphere"), ESearchCase::IgnoreCase) ||
				Name.Contains(TEXT("Sky_Sphere"), ESearchCase::IgnoreCase) ||
				Name.Contains(TEXT("SkyDome"), ESearchCase::IgnoreCase);
		}

		static bool IsShadingModelNonBackfaceCulledInRtShadows(const UMaterialInterface* Mat)
		{
			if (!Mat) return false;
			const FMaterialShadingModelField SM = Mat->GetShadingModels();
			return SM.HasShadingModel(MSM_Subsurface) ||
				SM.HasShadingModel(MSM_TwoSidedFoliage) ||
				SM.HasShadingModel(MSM_Eye) ||
				SM.HasShadingModel(MSM_Hair);
		}

#if WITH_EDITOR
		using FCubeArrayCallStack = TArray<const UMaterialExpressionMaterialFunctionCall*, TInlineAllocator<4>>;

		struct FCubeArrayLayerContext
		{
			const UMaterialFunctionInterface* ActiveLayerFunc = nullptr;
			EMaterialParameterAssociation ParamAssoc = EMaterialParameterAssociation::GlobalParameter;
			int32 ParamIndex = INDEX_NONE;
			// Exact FunctionInput node(s) wired by UMaterialExpressionMaterialAttributeLayers::RebuildLayerGraph
			// (Layers: FunctionInputs[0] when LayersExpr->Input is connected; Blends: resolved Bottom/Top MA slots).
			const UMaterialExpressionFunctionInput* BoundStackInput0 = nullptr;
			const UMaterialExpressionFunctionInput* BoundStackInput1 = nullptr;

			bool operator==(const FCubeArrayLayerContext& Other) const
			{
				return ActiveLayerFunc == Other.ActiveLayerFunc &&
					ParamAssoc == Other.ParamAssoc &&
					ParamIndex == Other.ParamIndex &&
					BoundStackInput0 == Other.BoundStackInput0 &&
					BoundStackInput1 == Other.BoundStackInput1;
			}
		};

		struct FCubeArrayVisitKey
		{
			const UMaterialExpression* Expr = nullptr;
			int32 OutputIndex = INDEX_NONE;
			FCubeArrayLayerContext LayerCtx;
			FCubeArrayCallStack CallStack;

			bool operator==(const FCubeArrayVisitKey& Other) const
			{
				return Expr == Other.Expr &&
					OutputIndex == Other.OutputIndex &&
					LayerCtx == Other.LayerCtx &&
					CallStack == Other.CallStack;
			}
		};

		FORCEINLINE uint32 GetTypeHash(const FCubeArrayVisitKey& K)
		{
			uint32 H = HashCombine(::GetTypeHash(K.Expr), ::GetTypeHash(K.OutputIndex));
			H = HashCombine(H, ::GetTypeHash(K.LayerCtx.ActiveLayerFunc));
			H = HashCombine(H, ::GetTypeHash(static_cast<int32>(K.LayerCtx.ParamAssoc)));
			H = HashCombine(H, ::GetTypeHash(K.LayerCtx.ParamIndex));
			H = HashCombine(H, ::GetTypeHash(K.LayerCtx.BoundStackInput0));
			H = HashCombine(H, ::GetTypeHash(K.LayerCtx.BoundStackInput1));
			for (const UMaterialExpressionMaterialFunctionCall* Call : K.CallStack)
			{
				H = HashCombine(H, ::GetTypeHash(Call));
			}
			return H;
		}

		static bool HasReadableFunctionExpressions(const UMaterialFunctionInterface* FuncInterface)
		{
			if (!FuncInterface) return false;
			const UMaterialFunction* BaseFn = FuncInterface->GetBaseFunction();
			return BaseFn != nullptr && BaseFn->GetEditorOnlyData() != nullptr;
		}

		static void ResolveFunctionCallOutputs(
			const UMaterialExpressionMaterialFunctionCall* FuncCall,
			int32 RequestedOutputIndex,
			TArray<const UMaterialExpressionFunctionOutput*, TInlineAllocator<4>>& OutOutputs)
		{
			if (!FuncCall || !FuncCall->MaterialFunction) return;

			if (FuncCall->FunctionOutputs.IsValidIndex(RequestedOutputIndex))
			{
				const FFunctionExpressionOutput& FuncOut = FuncCall->FunctionOutputs[RequestedOutputIndex];
				if (FuncOut.ExpressionOutput)
				{
					OutOutputs.Add(FuncOut.ExpressionOutput);
					return;
				}
				if (FuncOut.ExpressionOutputId.IsValid() && HasReadableFunctionExpressions(FuncCall->MaterialFunction))
				{
					for (const TObjectPtr<UMaterialExpression>& Expr : FuncCall->MaterialFunction->GetExpressions())
					{
						if (const UMaterialExpressionFunctionOutput* Candidate = Cast<UMaterialExpressionFunctionOutput>(Expr.Get()))
						{
							if (Candidate->Id == FuncOut.ExpressionOutputId)
							{
								OutOutputs.Add(Candidate);
								return;
							}
						}
					}
				}
			}

			if (!HasReadableFunctionExpressions(FuncCall->MaterialFunction)) return;

			// Fallback when FunctionOutputs was not populated or OutputIndex is unmapped: inspect all function outputs.
			for (const TObjectPtr<UMaterialExpression>& Expr : FuncCall->MaterialFunction->GetExpressions())
			{
				if (const UMaterialExpressionFunctionOutput* Candidate = Cast<UMaterialExpressionFunctionOutput>(Expr.Get()))
				{
					OutOutputs.Add(Candidate);
				}
			}
		}

		static bool FindStaticSwitchOverrideInMfiChain(
			const UMaterialFunctionInterface* FuncInterface,
			FName ParameterName,
			bool& OutValue)
		{
			const UMaterialFunctionInstance* CurMfi = Cast<UMaterialFunctionInstance>(FuncInterface);
			for (int32 MfiDepth = 0; CurMfi != nullptr && MfiDepth < 16; ++MfiDepth)
			{
				for (const FStaticSwitchParameter& SSP : CurMfi->StaticSwitchParameterValues)
				{
					if (SSP.bOverride && SSP.ParameterInfo.Name == ParameterName)
					{
						OutValue = SSP.Value;
						return true;
					}
				}
				CurMfi = Cast<UMaterialFunctionInstance>(CurMfi->Parent);
			}
			return false;
		}

		static const FExpressionInput* TryResolveStaticSwitchBranch(
			const UMaterialInterface* Mat,
			const UMaterialExpression* Expr,
			const FCubeArrayLayerContext& LayerCtx,
			const FCubeArrayCallStack& CallStack)
		{
			if (const UMaterialExpressionStaticSwitch* StaticSwitch = Cast<UMaterialExpressionStaticSwitch>(Expr))
			{
				if (!StaticSwitch->Value.IsConnected())
				{
					return StaticSwitch->DefaultValue ? &StaticSwitch->A : &StaticSwitch->B;
				}
				return nullptr;
			}
			if (const UMaterialExpressionStaticSwitchParameter* SwitchParam = Cast<UMaterialExpressionStaticSwitchParameter>(Expr))
			{
				// DynamicBranch compiles both branches into the shader; only prune statically compiled switches.
				if (SwitchParam->DynamicBranch)
				{
					return nullptr;
				}
				bool bBranchVal = (SwitchParam->DefaultValue != 0);
				if (!SwitchParam->ParameterName.IsNone())
				{
					bool bFoundOverride = false;
					if (Mat)
					{
						FGuid DummyGuid;
						if (Mat->GetStaticSwitchParameterValue(
							FHashedMaterialParameterInfo(SwitchParam->ParameterName, LayerCtx.ParamAssoc, LayerCtx.ParamIndex),
							bBranchVal, DummyGuid, /*bOveriddenOnly=*/true))
						{
							bFoundOverride = true;
						}
					}
					if (!bFoundOverride && FindStaticSwitchOverrideInMfiChain(LayerCtx.ActiveLayerFunc, SwitchParam->ParameterName, bBranchVal))
					{
						bFoundOverride = true;
					}
					if (!bFoundOverride)
					{
						for (int32 i = 0; i < CallStack.Num(); ++i)
						{
							if (FindStaticSwitchOverrideInMfiChain(CallStack[i]->MaterialFunction, SwitchParam->ParameterName, bBranchVal))
							{
								break;
							}
						}
					}
				}
				return bBranchVal ? &SwitchParam->A : &SwitchParam->B;
			}
			return nullptr;
		}

		static const FExpressionInput* ResolveFunctionCallInput(
			const UMaterialExpressionMaterialFunctionCall* FuncCall,
			const UMaterialExpressionFunctionInput* FuncInput)
		{
			if (!FuncCall || !FuncInput) return nullptr;
			for (const FFunctionExpressionInput& Entry : FuncCall->FunctionInputs)
			{
				if (Entry.ExpressionInput == FuncInput ||
					(FuncInput->Id.IsValid() && Entry.ExpressionInputId == FuncInput->Id))
				{
					return &Entry.Input;
				}
			}
			return nullptr;
		}

		static const UTexture* FindTextureOverrideInMfiChain(
			const UMaterialFunctionInterface* FuncInterface,
			FName ParameterName)
		{
			const UMaterialFunctionInstance* CurMfi = Cast<UMaterialFunctionInstance>(FuncInterface);
			for (int32 MfiDepth = 0; CurMfi != nullptr && MfiDepth < 16; ++MfiDepth)
			{
				for (const FTextureParameterValue& TPV : CurMfi->TextureParameterValues)
				{
					if (TPV.ParameterInfo.Name == ParameterName && TPV.ParameterValue != nullptr)
					{
						return TPV.ParameterValue;
					}
				}
				CurMfi = Cast<UMaterialFunctionInstance>(CurMfi->Parent);
			}
			return nullptr;
		}

		static const UTexture* ResolveEffectiveTextureForBaseExpr(
			const UMaterialInterface* Mat,
			const UMaterialExpressionTextureBase* TexBase,
			const FCubeArrayLayerContext& LayerCtx,
			const FCubeArrayCallStack& CallStack)
		{
			if (!TexBase) return nullptr;
			if (const UMaterialExpressionTextureSampleParameter* Param = Cast<UMaterialExpressionTextureSampleParameter>(TexBase))
			{
				if (!Param->ParameterName.IsNone())
				{
					// 1. MaterialInstance explicit overrides (including Layer/Blend associations) take highest priority.
					if (Mat)
					{
						UTexture* OverrideTex = nullptr;
						if (Mat->GetTextureParameterValue(
							FHashedMaterialParameterInfo(Param->ParameterName, LayerCtx.ParamAssoc, LayerCtx.ParamIndex),
							OverrideTex,
							/*bOveriddenOnly=*/true) && OverrideTex != nullptr)
						{
							return OverrideTex;
						}
					}

					// 2. Active Material Layer / Blend FunctionInstance is outermost relative to inner calls.
					if (const UTexture* LayerMfiTex = FindTextureOverrideInMfiChain(LayerCtx.ActiveLayerFunc, Param->ParameterName))
					{
						return LayerMfiTex;
					}

					// 3. Outer MaterialFunctionInstance calls override inner calls (HLSLMaterialTranslator.cpp:5212).
					for (int32 i = 0; i < CallStack.Num(); ++i)
					{
						if (const UTexture* CallMfiTex = FindTextureOverrideInMfiChain(CallStack[i]->MaterialFunction, Param->ParameterName))
						{
							return CallMfiTex;
						}
					}
				}
			}
			return TexBase->Texture;
		}

		static bool IsFunctionCallCycle(
			const FCubeArrayCallStack& CallStack,
			const UMaterialExpressionMaterialFunctionCall* CandidateCall)
		{
			if (!CandidateCall || !CandidateCall->MaterialFunction) return true;
			const UMaterialFunction* CandidateBase = CandidateCall->MaterialFunction->GetBaseFunction();
			for (const UMaterialExpressionMaterialFunctionCall* ActiveCall : CallStack)
			{
				if (ActiveCall == CandidateCall ||
					ActiveCall->MaterialFunction == CandidateCall->MaterialFunction ||
					(CandidateBase != nullptr && ActiveCall->MaterialFunction && ActiveCall->MaterialFunction->GetBaseFunction() == CandidateBase))
				{
					return true;
				}
			}
			return false;
		}

		static bool DoesTextureObjectInputResolveToCubeArray(
			const UMaterialInterface* Mat,
			const FExpressionInput& RootInput,
			const FCubeArrayLayerContext& RootLayerCtx,
			const FCubeArrayCallStack& RootCallStack)
		{
			struct FTraceWorkItem
			{
				FExpressionInput Input;
				FCubeArrayLayerContext LayerCtx;
				FCubeArrayCallStack CallStack;
			};

			TArray<FTraceWorkItem> Worklist;
			TSet<FCubeArrayVisitKey> TraceVisited;
			Worklist.Add({ RootInput, RootLayerCtx, RootCallStack });

			while (!Worklist.IsEmpty())
			{
				FTraceWorkItem Item = Worklist.Pop(EAllowShrinking::No);
				const FExpressionInput Traced = Item.Input.GetTracedInput();
				const UMaterialExpression* Expr = Traced.Expression;
				if (!Expr) continue;

				const int32 KeyOutIdx = Cast<UMaterialExpressionMaterialFunctionCall>(Expr) ? Traced.OutputIndex : INDEX_NONE;
				FCubeArrayVisitKey Key{ Expr, KeyOutIdx, Item.LayerCtx, Item.CallStack };
				if (TraceVisited.Contains(Key)) continue;
				TraceVisited.Add(Key);

				if (const UMaterialExpressionTextureBase* TexBase = Cast<UMaterialExpressionTextureBase>(Expr))
				{
					if (Cast<UTextureCubeArray>(ResolveEffectiveTextureForBaseExpr(Mat, TexBase, Item.LayerCtx, Item.CallStack)) != nullptr)
					{
						return true;
					}
					continue;
				}

				if (const UMaterialExpressionFunctionInput* FuncInput = Cast<UMaterialExpressionFunctionInput>(Expr))
				{
					bool bResolvedCaller = false;
					if (!Item.CallStack.IsEmpty())
					{
						const UMaterialExpressionMaterialFunctionCall* TopCall = Item.CallStack.Last();
						FCubeArrayCallStack ParentStack = Item.CallStack;
						ParentStack.Pop();
						if (const FExpressionInput* CallerInput = ResolveFunctionCallInput(TopCall, FuncInput))
						{
							const FExpressionInput TracedCaller = CallerInput->GetTracedInput();
							if (TracedCaller.Expression != nullptr)
							{
								Worklist.Add({ TracedCaller, Item.LayerCtx, MoveTemp(ParentStack) });
								bResolvedCaller = true;
							}
						}
					}
					const bool bIsLayerStackBoundInput =
						Item.CallStack.IsEmpty() &&
						(FuncInput == Item.LayerCtx.BoundStackInput0 || FuncInput == Item.LayerCtx.BoundStackInput1);
					if (!bResolvedCaller &&
						!bIsLayerStackBoundInput &&
						FuncInput->bUsePreviewValueAsDefault &&
						FuncInput->Preview.GetTracedInput().Expression != nullptr)
					{
						Worklist.Add({ FuncInput->Preview, Item.LayerCtx, MoveTemp(Item.CallStack) });
					}
					continue;
				}

				if (const UMaterialExpressionMaterialFunctionCall* InnerCall = Cast<UMaterialExpressionMaterialFunctionCall>(Expr))
				{
					if (!IsFunctionCallCycle(Item.CallStack, InnerCall))
					{
						FCubeArrayCallStack ChildStack = Item.CallStack;
						ChildStack.Add(InnerCall);
						TArray<const UMaterialExpressionFunctionOutput*, TInlineAllocator<4>> FuncOutputs;
						ResolveFunctionCallOutputs(InnerCall, Traced.OutputIndex, FuncOutputs);
						for (const UMaterialExpressionFunctionOutput* FuncOut : FuncOutputs)
						{
							if (FuncOut && FuncOut->A.IsConnected())
							{
								Worklist.Add({ FuncOut->A, Item.LayerCtx, ChildStack });
							}
						}
					}
					continue;
				}

				// Handle compile-time switches that pass MCT_Texture objects through.
				if (const FExpressionInput* ResolvedSwitchIn = TryResolveStaticSwitchBranch(Mat, Expr, Item.LayerCtx, Item.CallStack))
				{
					if (ResolvedSwitchIn->IsConnected())
					{
						Worklist.Add({ *ResolvedSwitchIn, Item.LayerCtx, Item.CallStack });
					}
					continue;
				}
				if (Expr->IsA<UMaterialExpressionStaticSwitch>() ||
					Expr->IsA<UMaterialExpressionStaticSwitchParameter>() ||
					Expr->IsA<UMaterialExpressionQualitySwitch>() ||
					Expr->IsA<UMaterialExpressionFeatureLevelSwitch>() ||
					Expr->IsA<UMaterialExpressionShadingPathSwitch>() ||
					Expr->IsA<UMaterialExpressionSwitch>())
				{
					for (int32 InputIdx = 0; ; ++InputIdx)
					{
						const FExpressionInput* SubIn = Expr->GetInput(InputIdx);
						if (!SubIn) break;
						if (SubIn->IsConnected())
						{
							Worklist.Add({ *SubIn, Item.LayerCtx, Item.CallStack });
						}
					}
				}
			}

			return false;
		}
#endif // WITH_EDITOR

		static bool MaterialHasCubeArraySampleWithoutExplicitMip(const UMaterialInterface* Mat)
		{
			if (!Mat) return false;
#if WITH_EDITOR
			if (UMaterial* BaseMat = const_cast<UMaterial*>(Mat->GetMaterial()))
			{
				// DXR closesthit (TMaterialCHS) only compiles for MD_Surface materials (RayTracingMaterialHitShaders.cpp:162).
				if (BaseMat->MaterialDomain != MD_Surface)
				{
					return false;
				}
				// UMaterial::GetExpressionInputForProperty dereferences GetEditorOnlyData() without a null check.
				if (!BaseMat->GetEditorOnlyData())
				{
					return false;
				}

				// Iterative heap-worklist reachability walk from active compiled material outputs (MaterialAttributes,
				// MP_MAX including Substrate FrontMaterial, CustomOutputs, and active MaterialAttributeLayers).
				// No recursion-depth cutoff ensures deep material graphs are never truncated and Visited is never poisoned.
				struct FWalkWorkItem
				{
					const UMaterialExpression* Expr = nullptr;
					int32 OutputIndex = INDEX_NONE;
					FCubeArrayLayerContext LayerCtx;
					FCubeArrayCallStack CallStack;
				};

				TArray<FWalkWorkItem> Worklist;
				TSet<FCubeArrayVisitKey> Visited;
				const FCubeArrayLayerContext RootLayerCtx;
				const FCubeArrayCallStack RootStack;

				auto EnqueueInput = [&](const FExpressionInput& In, const FCubeArrayLayerContext& Ctx, const FCubeArrayCallStack& Stack)
				{
					if (!In.IsConnected()) return;
					const FExpressionInput Traced = In.GetTracedInput();
					if (Traced.Expression != nullptr)
					{
						Worklist.Add({ Traced.Expression, Traced.OutputIndex, Ctx, Stack });
					}
				};

				if (BaseMat->bUseMaterialAttributes)
				{
					if (const FExpressionInput* AttrIn = BaseMat->GetExpressionInputForProperty(MP_MaterialAttributes))
					{
						EnqueueInput(*AttrIn, RootLayerCtx, RootStack);
					}
				}
				else
				{
					for (int32 MPIdx = 0; MPIdx < MP_MAX; ++MPIdx)
					{
						const EMaterialProperty Prop = static_cast<EMaterialProperty>(MPIdx);
						if (Prop == MP_MaterialAttributes) continue;
						// Vertex-only material properties (SF_Vertex) never compile into DXR closesthit shaders (TMaterialCHS).
						if (Prop == MP_WorldPositionOffset || (Prop >= MP_CustomizedUVs0 && Prop <= MP_CustomizedUVs7)) continue;
						if (const FExpressionInput* PropIn = BaseMat->GetExpressionInputForProperty(Prop))
						{
							EnqueueInput(*PropIn, RootLayerCtx, RootStack);
						}
					}
				}

				TArray<UMaterialExpressionCustomOutput*> CustomOutputs;
				BaseMat->GetAllCustomOutputExpressions(CustomOutputs);
				for (UMaterialExpressionCustomOutput* CustomOut : CustomOutputs)
				{
					if (!CustomOut) continue;
					// Skip vertex-only CustomOutputs (e.g. UMaterialExpressionFirstPersonOutput -> SF_Vertex) that never enter DXR closesthit.
					bool bHasPixelFreqOutput = false;
					const int32 NumCustOutputs = FMath::Max(1, CustomOut->GetNumOutputs());
					for (int32 CustOutIdx = 0; CustOutIdx < NumCustOutputs; ++CustOutIdx)
					{
						if (CustomOut->GetShaderFrequency(static_cast<uint32>(CustOutIdx)) == SF_Pixel)
						{
							bHasPixelFreqOutput = true;
							break;
						}
					}
					if (bHasPixelFreqOutput)
					{
						Worklist.Add({ CustomOut, INDEX_NONE, RootLayerCtx, RootStack });
					}
				}

				while (!Worklist.IsEmpty())
				{
					FWalkWorkItem Item = Worklist.Pop(EAllowShrinking::No);
					const UMaterialExpression* Expr = Item.Expr;
					if (!Expr) continue;

					const int32 KeyOutIdx = Cast<UMaterialExpressionMaterialFunctionCall>(Expr) ? Item.OutputIndex : INDEX_NONE;
					FCubeArrayVisitKey Key{ Expr, KeyOutIdx, Item.LayerCtx, Item.CallStack };
					if (Visited.Contains(Key)) continue;
					Visited.Add(Key);

					if (const UMaterialExpressionTextureSample* TexSample = Cast<UMaterialExpressionTextureSample>(Expr))
					{
						// UMaterialExpressionTextureObjectParameter inherits from UMaterialExpressionTextureSampleParameter
						// without emitting a Sample opcode (it outputs MCT_Texture and hides MipValueMode).
						if (TexSample->MipValueMode == TMVM_None &&
							TexSample->GatherMode == TGM_None &&
							Cast<UMaterialExpressionTextureObjectParameter>(TexSample) == nullptr)
						{
							if (TexSample->TextureObject.GetTracedInput().Expression != nullptr)
							{
								if (DoesTextureObjectInputResolveToCubeArray(Mat, TexSample->TextureObject, Item.LayerCtx, Item.CallStack))
								{
									return true;
								}
							}
							else
							{
								const UTexture* EffectiveTex = ResolveEffectiveTextureForBaseExpr(Mat, TexSample, Item.LayerCtx, Item.CallStack);
								if (Cast<UMaterialExpressionTextureSampleParameterCubeArray>(TexSample) != nullptr ||
									Cast<UTextureCubeArray>(EffectiveTex) != nullptr)
								{
									return true;
								}
							}
						}
					}

					if (const UMaterialExpressionMaterialFunctionCall* FuncCall = Cast<UMaterialExpressionMaterialFunctionCall>(Expr))
					{
						if (!IsFunctionCallCycle(Item.CallStack, FuncCall))
						{
							FCubeArrayCallStack ChildStack = Item.CallStack;
							ChildStack.Add(FuncCall);
							TArray<const UMaterialExpressionFunctionOutput*, TInlineAllocator<4>> FuncOutputs;
							ResolveFunctionCallOutputs(FuncCall, Item.OutputIndex, FuncOutputs);
							for (const UMaterialExpressionFunctionOutput* FuncOut : FuncOutputs)
							{
								if (FuncOut)
								{
									EnqueueInput(FuncOut->A, Item.LayerCtx, ChildStack);
								}
							}
						}
						// Only caller inputs actually consumed by reachable FunctionInput nodes inside the function are walked.
						continue;
					}

					if (const UMaterialExpressionFunctionInput* FuncInput = Cast<UMaterialExpressionFunctionInput>(Expr))
					{
						bool bResolvedCaller = false;
						if (!Item.CallStack.IsEmpty())
						{
							const UMaterialExpressionMaterialFunctionCall* TopCall = Item.CallStack.Last();
							FCubeArrayCallStack ParentStack = Item.CallStack;
							ParentStack.Pop();
							if (const FExpressionInput* CallerInput = ResolveFunctionCallInput(TopCall, FuncInput))
							{
								const FExpressionInput TracedCaller = CallerInput->GetTracedInput();
								if (TracedCaller.Expression != nullptr)
								{
									Worklist.Add({ TracedCaller.Expression, TracedCaller.OutputIndex, Item.LayerCtx, MoveTemp(ParentStack) });
									bResolvedCaller = true;
								}
							}
						}
						const bool bIsLayerStackBoundInput =
							Item.CallStack.IsEmpty() &&
							(FuncInput == Item.LayerCtx.BoundStackInput0 || FuncInput == Item.LayerCtx.BoundStackInput1);
						if (!bResolvedCaller && !bIsLayerStackBoundInput && FuncInput->bUsePreviewValueAsDefault)
						{
							EnqueueInput(FuncInput->Preview, Item.LayerCtx, Item.CallStack);
						}
						continue;
					}

					if (const UMaterialExpressionMaterialAttributeLayers* LayersExpr = Cast<UMaterialExpressionMaterialAttributeLayers>(Expr))
					{
						EnqueueInput(LayersExpr->Input, Item.LayerCtx, Item.CallStack);

						FMaterialLayersFunctions LayersData;
						const bool bHasInstanceLayers = Mat && Mat->GetMaterialLayers(LayersData);
						const TArray<bool>& LayerStates = bHasInstanceLayers
							? LayersData.EditorOnly.LayerStates
							: LayersExpr->GetLayerStates();
						const bool bHasConnectedBaseInput = (LayersExpr->Input.GetTracedInput().Expression != nullptr);

						int32 NumActiveLayers = 0;
						auto IsLayerActiveAt = [&](int32 LayerIdx) -> bool
						{
							if (LayerStates.IsValidIndex(LayerIdx) && !LayerStates[LayerIdx]) return false;
							if (bHasInstanceLayers)
							{
								return LayersData.Layers.IsValidIndex(LayerIdx) && LayersData.Layers[LayerIdx].Get() != nullptr;
							}
							const TArray<UMaterialFunctionInterface*>& DefLayers = LayersExpr->GetLayers();
							return DefLayers.IsValidIndex(LayerIdx) && DefLayers[LayerIdx] != nullptr;
						};
						const int32 TotalLayerSlots = bHasInstanceLayers
							? LayersData.Layers.Num()
							: LayersExpr->GetLayers().Num();
						for (int32 LayerIdx = 0; LayerIdx < TotalLayerSlots; ++LayerIdx)
						{
							if (IsLayerActiveAt(LayerIdx)) ++NumActiveLayers;
						}

						auto EnqueueLayerFunction = [&](
							const UMaterialFunctionInterface* LayerFunc,
							EMaterialParameterAssociation Assoc,
							int32 AssocIdx)
						{
							if (!LayerFunc) return;
							FCubeArrayLayerContext SubLayerCtx{ LayerFunc, Assoc, AssocIdx, nullptr, nullptr };

							// Match UMaterialExpressionMaterialAttributeLayers::RebuildLayerGraph (MaterialExpressions.cpp:7467-7640)
							// so only the exact compiler-bound stack input(s) skip Preview fallback while non-stack MA inputs still walk Preview.
							TArray<FFunctionExpressionInput> FnInputs;
							TArray<FFunctionExpressionOutput> FnOutputs;
							LayerFunc->GetInputsAndOutputs(FnInputs, FnOutputs);
							if (Assoc == EMaterialParameterAssociation::LayerParameter)
							{
								if (bHasConnectedBaseInput && FnInputs.Num() > 0)
								{
									SubLayerCtx.BoundStackInput0 = FnInputs[0].ExpressionInput;
								}
							}
							else if (Assoc == EMaterialParameterAssociation::BlendParameter && NumActiveLayers >= 2)
							{
								const UMaterialExpressionFunctionInput* BottomSlot = nullptr;
								const UMaterialExpressionFunctionInput* TopSlot = nullptr;
								for (const FFunctionExpressionInput& InSlot : FnInputs)
								{
									const UMaterialExpressionFunctionInput* FI = InSlot.ExpressionInput;
									if (!FI || FI->InputType != FunctionInput_MaterialAttributes) continue;
									if (!BottomSlot && FI->BlendInputRelevance == EBlendInputRelevance::Bottom)
									{
										BottomSlot = FI;
									}
									else if (!TopSlot && FI->BlendInputRelevance == EBlendInputRelevance::Top)
									{
										TopSlot = FI;
									}
								}
								if (!BottomSlot || !TopSlot)
								{
									for (const FFunctionExpressionInput& InSlot : FnInputs)
									{
										const UMaterialExpressionFunctionInput* FI = InSlot.ExpressionInput;
										if (!FI || FI->InputType != FunctionInput_MaterialAttributes) continue;
										if (FI->BlendInputRelevance == EBlendInputRelevance::Bottom ||
											FI->BlendInputRelevance == EBlendInputRelevance::Top)
										{
											continue;
										}
										if (!BottomSlot) { BottomSlot = FI; }
										else if (!TopSlot) { TopSlot = FI; break; }
									}
								}
								SubLayerCtx.BoundStackInput0 = BottomSlot;
								SubLayerCtx.BoundStackInput1 = TopSlot;
							}

							const FCubeArrayCallStack EmptyStack;
							if (HasReadableFunctionExpressions(LayerFunc))
							{
								for (const TObjectPtr<UMaterialExpression>& LayerExpr : LayerFunc->GetExpressions())
								{
									if (const UMaterialExpressionFunctionOutput* FuncOut = Cast<UMaterialExpressionFunctionOutput>(LayerExpr.Get()))
									{
										EnqueueInput(FuncOut->A, SubLayerCtx, EmptyStack);
									}
								}
							}
						};
						// Match UE 5.9 MaterialExpressions.cpp:7483-7548 (RebuildLayerGraph):
						// an active layer above index 0 whose Blends[LayerIdx - 1] is nullptr is OPAQUE and overwrites
						// all lower layers & blends in the stack — only walk from the highest opaque layer upward!
						TArray<int32, TInlineAllocator<8>> ActiveLayerIndices;
						for (int32 LayerIdx = 0; LayerIdx < TotalLayerSlots; ++LayerIdx)
						{
							if (IsLayerActiveAt(LayerIdx))
							{
								ActiveLayerIndices.Add(LayerIdx);
							}
						}
						auto GetBlendAt = [&](int32 BlendIdx) -> const UMaterialFunctionInterface*
						{
							if (bHasInstanceLayers)
							{
								return LayersData.Blends.IsValidIndex(BlendIdx) ? LayersData.Blends[BlendIdx].Get() : nullptr;
							}
							const TArray<UMaterialFunctionInterface*>& DefBlends = LayersExpr->GetBlends();
							return DefBlends.IsValidIndex(BlendIdx) ? DefBlends[BlendIdx] : nullptr;
						};
						auto GetLayerAt = [&](int32 LayerIdx) -> const UMaterialFunctionInterface*
						{
							if (bHasInstanceLayers)
							{
								return LayersData.Layers.IsValidIndex(LayerIdx) ? LayersData.Layers[LayerIdx].Get() : nullptr;
							}
							const TArray<UMaterialFunctionInterface*>& DefLayers = LayersExpr->GetLayers();
							return DefLayers.IsValidIndex(LayerIdx) ? DefLayers[LayerIdx] : nullptr;
						};
						int32 StartActivePos = 0;
						for (int32 Pos = ActiveLayerIndices.Num() - 1; Pos >= 1; --Pos)
						{
							const int32 LayerIdx = ActiveLayerIndices[Pos];
							if (GetBlendAt(LayerIdx - 1) == nullptr)
							{
								StartActivePos = Pos;
								break;
							}
						}
						for (int32 Pos = StartActivePos; Pos < ActiveLayerIndices.Num(); ++Pos)
						{
							const int32 LayerIdx = ActiveLayerIndices[Pos];
							EnqueueLayerFunction(GetLayerAt(LayerIdx), EMaterialParameterAssociation::LayerParameter, LayerIdx);
							if (Pos > StartActivePos && LayerIdx >= 1)
							{
								if (const UMaterialFunctionInterface* BlendFn = GetBlendAt(LayerIdx - 1))
								{
									EnqueueLayerFunction(BlendFn, EMaterialParameterAssociation::BlendParameter, LayerIdx - 1);
								}
							}
						}
						continue;
					}

					if (const FExpressionInput* ResolvedSwitchIn = TryResolveStaticSwitchBranch(Mat, Expr, Item.LayerCtx, Item.CallStack))
					{
						EnqueueInput(*ResolvedSwitchIn, Item.LayerCtx, Item.CallStack);
						continue;
					}

					const UMaterialExpressionMakeMaterialAttributes* MakeMA = Cast<UMaterialExpressionMakeMaterialAttributes>(Expr);
					const UMaterialExpressionSetMaterialAttributes* SetMA = Cast<UMaterialExpressionSetMaterialAttributes>(Expr);
					for (int32 InputIdx = 0; ; ++InputIdx)
					{
						const FExpressionInput* SubIn = Expr->GetInput(InputIdx);
						if (!SubIn) break;
						// Vertex-only pins (WPO / CustomizedUVs0..7) inside Make/SetMaterialAttributes never enter DXR closesthit (SF_Pixel).
						if (MakeMA)
						{
							if (SubIn == &MakeMA->WorldPositionOffset ||
								(SubIn >= &MakeMA->CustomizedUVs[0] && SubIn <= &MakeMA->CustomizedUVs[7]))
							{
								continue;
							}
						}
						else if (SetMA && InputIdx >= 1 && SetMA->AttributeSetTypes.IsValidIndex(InputIdx - 1))
						{
							const EMaterialProperty SetProp = FMaterialAttributeDefinitionMap::GetProperty(SetMA->AttributeSetTypes[InputIdx - 1]);
							if (SetProp == MP_WorldPositionOffset || (SetProp >= MP_CustomizedUVs0 && SetProp <= MP_CustomizedUVs7))
							{
								continue;
							}
						}
						EnqueueInput(*SubIn, Item.LayerCtx, Item.CallStack);
					}
				}
			}
#endif
			return false;
		}

		static bool IsComponentEligibleForLumenHazardAudit(const UPrimitiveComponent* P)
		{
			return IsValid(P) &&
				P->IsRegistered() &&
				P->IsVisible() &&
				!P->bHiddenInGame &&
				!P->IsEditorOnly() &&
				Cast<UShapeComponent>(P) == nullptr &&
				!P->ComponentHasTag(TEXT("ADO_Ignore"));
		}

		static bool IsGroomComponentEligibleForZeroRbfCrashAudit(const UPrimitiveComponent* P)
		{
			return IsValid(P) &&
				!P->IsEditorOnly() &&
				!P->ComponentHasTag(TEXT("ADO_Ignore")) &&
				P->GetClass() != nullptr &&
				P->GetClass()->GetName().Contains(TEXT("GroomComponent"), ESearchCase::IgnoreCase);
		}

		static bool DoesLiveProxyConfirmCardSharingCollision(const UPrimitiveComponent* P)
		{
			if (!P) return false;
			if (const FPrimitiveSceneProxy* Proxy = P->GetSceneProxy())
			{
				// If a live proxy fell back to non-Nanite (unsupported material/platform), it is NOT in Nanite Lumen card sharing.
				return Proxy->IsNaniteMesh() && Proxy->IsCompatibleWithLumenCardSharing();
			}
			// Match UE 5.9 NaniteResourcesHelper.h:221-222,231,296-313 logical-AND across all material slots when
			// SceneProxy is absent (e.g. -NullRHI): requires at least one material slot, and every non-explicitly-opted-in
			// slot must have DetectCardSharingCompatibility!=0 and no per-instance/world-position opt-out.
			const int32 NumMats = P->GetNumMaterials();
			if (NumMats <= 0) return false;
			const bool bDetectCardSharing = GetCVarIntOrDefault(TEXT("r.LumenScene.SurfaceCache.DetectCardSharingCompatibility"), 1) != 0;
			for (int32 i = 0; i < NumMats; ++i)
			{
				const UMaterialInterface* SlotMat = P->GetMaterial(i);
				if (!SlotMat) continue;
				if (SlotMat->IsCompatibleWithLumenCardSharing()) continue;
				if (!bDetectCardSharing)
				{
					return false;
				}
				const UMaterial* BaseMat = SlotMat->GetMaterial();
				const FMaterialCachedExpressionData& Cached = BaseMat ? BaseMat->GetCachedExpressionData() : SlotMat->GetCachedExpressionData();
				if (Cached.bHasPerInstanceRandom || Cached.bHasPerInstanceCustomData || Cached.bHasWorldPosition)
				{
					return false;
				}
			}
			return true;
		}

#if WITH_EDITOR
		static bool CanModifyMaterialAsset(const UMaterial* Mat)
		{
			if (!Mat) return false;
			const UPackage* Pkg = Mat->GetOutermost();
			if (!Pkg) return false;
			const FString PkgName = Pkg->GetName();
			if (PkgName.StartsWith(TEXT("/Engine/Transient")))
			{
				return true;
			}
#if WITH_EDITORONLY_DATA
			if (Pkg->bIsCookedForEditor)
			{
				return false;
			}
#endif
			if (PkgName.StartsWith(TEXT("/Engine/")) || PkgName.StartsWith(TEXT("/Script/")))
			{
				return false;
			}
			// Protect built-in Engine plugin materials (e.g., /Niagara/, /MetaHuman/, /Water/, /ControlRig/)
			// which live under Engine/Plugins/ and are read-only install assets.
			FString Filename;
			if (FPackageName::TryConvertLongPackageNameToFilename(PkgName, Filename, FPackageName::GetAssetPackageExtension()))
			{
				const FString FullFilename = FPaths::ConvertRelativePathToFull(Filename);
				const FString FullEngineDir = FPaths::ConvertRelativePathToFull(FPaths::EngineDir());
				if (FPaths::IsUnderDirectory(FullFilename, FullEngineDir))
				{
					return false;
				}
			}
			return true;
		}

		static bool SaveUserMaterialPackage(UMaterial* Mat)
		{
			if (!CanModifyMaterialAsset(Mat)) return false;
			UPackage* Pkg = Mat->GetOutermost();
			if (!Pkg) return false;
			const FString PkgName = Pkg->GetName();
			if (PkgName.StartsWith(TEXT("/Engine/")) || PkgName.StartsWith(TEXT("/Script/")) || PkgName.StartsWith(TEXT("/Temp/")))
			{
				return false;
			}
			FString Filename;
			if (!FPackageName::TryConvertLongPackageNameToFilename(PkgName, Filename, FPackageName::GetAssetPackageExtension()))
			{
				return false;
			}
			FSavePackageArgs SaveArgs;
			SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
			return UPackage::SavePackage(Pkg, Mat, *Filename, SaveArgs);
		}
#endif // WITH_EDITOR
	} // namespace LumenHazardsDetail

	FLumenLightingHazardsReport AuditLumenAndRayTracingSceneHazards(UObject* TargetWorldOrActorOrMaterial)
	{
		FLumenLightingHazardsReport Report;

		const bool bAllowCardSharing = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.LumenScene.SurfaceCache.AllowCardSharing"), 1) != 0;
		const bool bDetectCardSharing = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.LumenScene.SurfaceCache.DetectCardSharingCompatibility"), 1) != 0;
		const bool bCullUnderground = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.LumenScene.SurfaceCache.CullUndergroundTexels"), 0) != 0;
		const bool bCardSharingCvarsActive = (bAllowCardSharing && bDetectCardSharing && !bCullUnderground);

		const int32 DefaultDynamicGiMethod = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.DynamicGlobalIlluminationMethod"), 1);
		const int32 DefaultReflectionMethod = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.ReflectionMethod"), 1);
		const bool bLumenGiAllowed = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.Lumen.DiffuseIndirect.Allow"), 1) != 0;
		const bool bLumenReflAllowed = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.Lumen.Reflections.Allow"), 1) != 0;

		// Split project compile-time ray tracing (r.RayTracing, gates Hazard 10 DXR closesthit compilation)
		// from runtime ray tracing (requires r.RayTracing.Enable != 0 per RenderUtils.cpp:2086-2092).
		const bool bRayTracingProjectEnabled = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.RayTracing"), 0) != 0;
		const bool bRayTracingRuntimeEnabled = bRayTracingProjectEnabled && (LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.RayTracing.Enable"), 1) != 0);
		// UE 5.9 CVarLumenUseHardwareRayTracing defaults to 1 (LumenHardwareRayTracingCommon.cpp:20-22).
		// LightingMode: 0=SurfaceCache, 1=HitLighting (GI+Reflections), 2=HitLightingForReflections (Reflections only).
		const bool bLumenHwrtCVar = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.Lumen.HardwareRayTracing"), 1) != 0;
		const int32 HwrtLightingMode = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.Lumen.HardwareRayTracing.LightingMode"), 0);
		const bool bHitLightingAllowed = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.Lumen.HardwareRayTracing.HitLighting.Allowed"), 1) != 0;
		const bool bReflHitLightingCVar = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.Lumen.Reflections.HardwareRayTracing.HitLighting"), 0) != 0;
		// UE 5.9 LumenReflections.cpp:790-793 & LumenHardwareRayTracingCommon.cpp:251-255:
		// Standalone Lumen Reflections (GI != Lumen, Reflections == Lumen) ONLY activates when HWRT + HitLighting
		// are supported & allowed (and r.Lumen.Reflections.Allow != 0), and unconditionally forces HitLightingForReflections ON.
		const bool bProjectLumenGi = bLumenGiAllowed && (DefaultDynamicGiMethod == static_cast<int32>(EDynamicGlobalIlluminationMethod::Lumen));
		const bool bProjectLumenRefl = bLumenReflAllowed && (DefaultReflectionMethod == static_cast<int32>(EReflectionMethod::Lumen));
		const bool bProjectStandaloneLumenRefl = !bProjectLumenGi && bProjectLumenRefl &&
			bRayTracingRuntimeEnabled && bLumenHwrtCVar && bHitLightingAllowed;
		const bool bProjectLumenActive = (bProjectLumenGi || bProjectStandaloneLumenRefl);
		// UE 5.9 LumenSceneRendering.cpp:2185-2191: Lumen Surface Cache (AllowSurfaceCacheCardSharing) only runs
		// when Lumen Diffuse GI is active, NOT under Standalone Lumen Reflections (which uses HWRT HitLighting).
		Report.bLumenCardSharingActive = (bCardSharingCvarsActive && bProjectLumenGi);
		const bool bLumenHwrt = bRayTracingRuntimeEnabled && bProjectLumenActive && bLumenHwrtCVar;
		Report.bLumenHardwareRayTracingActive = bLumenHwrt;
		const bool bProjectGiHitLighting = bLumenHwrt && bProjectLumenGi && bHitLightingAllowed && (HwrtLightingMode == 1);
		const bool bProjectReflHitLighting = bLumenHwrt && bProjectLumenRefl && (
			bProjectStandaloneLumenRefl ||
			(bHitLightingAllowed && (HwrtLightingMode == 1 || HwrtLightingMode == 2)) ||
			bReflHitLightingCVar);
		Report.bLumenHitLightingActive = (bProjectGiHitLighting || bProjectReflHitLighting);
		const bool bRtShadowsSupported = bRayTracingRuntimeEnabled && (LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.RayTracing.Shadows.Supported"), 1) != 0);
		// UE 5.9 r.RayTracing.Shadows defaults to 0 (per-light ECastRayTracedShadow::Enabled still overrides when Supported==1).
		Report.bRayTracedShadowsEnabled = bRtShadowsSupported && (LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.RayTracing.Shadows"), 0) != 0);
		const bool bRtShadowsPoint = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.RayTracing.Shadows.Lights.Point"), 1) != 0;
		const bool bRtShadowsSpot = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.RayTracing.Shadows.Lights.Spot"), 1) != 0;
		const bool bRtShadowsRect = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.RayTracing.Shadows.Lights.Rect"), 1) != 0;

		const bool bRefractionEnabledForProject = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.Lumen.Reflections.HardwareRayTracing.Translucent.Refraction.EnableForProject"), 1) != 0;
		int32 EffectiveMaxRefractionBounces = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.Lumen.Reflections.HardwareRayTracing.Translucent.MaxRefractionBounces"), 0);
		const bool bLandscapeVertexMask = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.RayTracing.Geometry.Landscape.VertexMask"), 0) != 0;
		// UE 5.9 MegaLights::IsEnabled requires r.MegaLights.Supported!=0 (default 1), r.MegaLights.HardwareRayTracing!=0
		// (default 1, MegaLightsRayTracing.cpp:150,355-359), r.MegaLights.Allowed!=0 (default 1, scalability kill-switch),
		// and r.MegaLights.EnableForProject!=0 (default 0) or a PPV bOverride_bMegaLights override.
		const bool bMegaLightsSupported = bRayTracingRuntimeEnabled &&
			(LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.MegaLights.Supported"), 1) != 0) &&
			(LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.MegaLights.HardwareRayTracing"), 1) != 0);
		const bool bMegaLightsAllowed = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.MegaLights.Allowed"), 1) != 0;
		const bool bMegaLightsProjectEnabled = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.MegaLights.EnableForProject"), 0) != 0;
		const int32 MegaLightsDefaultShadowMethod = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.MegaLights.DefaultShadowMethod"), 0);
		const bool bVsmEnabled = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.Shadow.Virtual.Enable"), 1) != 0;
		const bool bVsmCacheEnabled = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.Shadow.Virtual.Cache"), 1) != 0;
		const bool bVsmNonNaniteCoarse = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.Shadow.Virtual.NonNanite.IncludeInCoarsePages"), 1) != 0;
		const int32 VsmDistantLightMode = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.Shadow.Virtual.DistantLightMode"), 1);
		const int32 VsmMaxDistantUpdatePerFrame = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.Shadow.Virtual.MaxDistantUpdatePerFrame"), 1);
		const int32 VsmMipModeLocal = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.Shadow.Virtual.MarkPixelPagesMipModeLocal"), 0);
		int32 DynamicGiMethod = DefaultDynamicGiMethod;
		int32 ReflectionMethod = DefaultReflectionMethod;
		const bool bMeshDistanceFields = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.GenerateMeshDistanceFields"), 0) != 0;
		const bool bDistanceFieldAo = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.DistanceFieldAO"), 1) != 0;
		const bool bAoUseHistory = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.AOUseHistory"), 1) != 0;
		const int32 AoQuality = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.AOQuality"), 2);
		const bool bAllowStaticLighting = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.AllowStaticLighting"), 1) != 0;
		const bool bLocalExposureEnabled = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.LocalExposure"), 1) > 0;
		const bool bDefaultAutoExposureEnabled = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.DefaultFeature.AutoExposure"), 1) != 0;
		const int32 DefaultAutoExposureMethod = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.DefaultFeature.AutoExposure.Method"), 0);
		const float DefaultLocalExposureShadowContrast = FMath::Clamp(
			LumenHazardsDetail::GetCVarFloatOrDefault(TEXT("r.DefaultFeature.LocalExposure.ShadowContrastScale"), 1.0f), 0.0f, 1.0f);
		const float DefaultLocalExposureHighlightContrast = FMath::Clamp(
			LumenHazardsDetail::GetCVarFloatOrDefault(TEXT("r.DefaultFeature.LocalExposure.HighlightContrastScale"), 1.0f), 0.0f, 1.0f);
		const float PreExposureOverride = LumenHazardsDetail::GetCVarFloatOrDefault(TEXT("r.EyeAdaptation.PreExposureOverride"), 0.0f);
		// UE 5.9 r.ScreenPercentage defaults to 0.0f ("use r.ScreenPercentage.Default", which defaults to 100.0f).
		const float RawScreenPercentage = LumenHazardsDetail::GetCVarFloatOrDefault(TEXT("r.ScreenPercentage"), 0.0f);
		const float EffectiveScreenPercentage = (RawScreenPercentage > 0.0f)
			? RawScreenPercentage
			: LumenHazardsDetail::GetCVarFloatOrDefault(TEXT("r.ScreenPercentage.Default"), 100.0f);
		const bool bDynamicResEnabled = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.DynamicRes.OperationMode"), 0) != 0;
		const bool bAllowOcclusionQueries = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.AllowOcclusionQueries"), 1) != 0;
		const int32 HzbOcclusionMode = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("r.HZBOcclusion"), 0);
		const bool bInstancedStereo = LumenHazardsDetail::GetCVarIntOrDefault(TEXT("vr.InstancedStereo"), 0) != 0;
		const float AvoidSelfIntersectDist = LumenHazardsDetail::GetCVarFloatOrDefault(TEXT("r.RayTracing.Shadows.AvoidSelfIntersectionTraceDistance"), 1.0f);

		// Direct UMaterialInterface* audit path (no world required)
		if (UMaterialInterface* DirectMat = Cast<UMaterialInterface>(TargetWorldOrActorOrMaterial))
		{
			Report.TargetName = DirectMat->GetName();
			Report.InspectedMaterialCount = 1;
			if (Report.bLumenCardSharingActive && LumenHazardsDetail::IsMaterialAffectedByCardSharingCpdBug(DirectMat))
			{
				Report.CardSharingCpdCollisionCount = 1;
				Report.CardSharingCpdOffendingMaterials.AddUnique(DirectMat->GetPathName());
				Report.FailureCodes.AddUnique(TEXT("LUMEN_CARD_SHARING_CPD_COLLISION"));
				Report.RecommendedActions.Add(TEXT("Run auto_fix_lumen_card_sharing_for_custom_primitive_data (zero-shader-cost per-material workaround) or set r.LumenScene.SurfaceCache.DetectCardSharingCompatibility 0."));
			}
			if (bRayTracingProjectEnabled && LumenHazardsDetail::MaterialHasCubeArraySampleWithoutExplicitMip(DirectMat))
			{
				Report.HwrtCubeArrayOpcodeMaterialCount = 1;
				Report.HwrtCubeArrayOpcodeMaterialNames.AddUnique(DirectMat->GetPathName());
				Report.FailureCodes.AddUnique(TEXT("HWRT_TEXTURE_CUBE_ARRAY_SAMPLE_OPCODE_ERROR"));
				Report.RecommendedActions.Add(TEXT("UE-263190: TextureCubeArraySample omits USE_FORCE_TEXTURE_MIP in UE 5.9, failing DXR closesthit compile with 'Opcode Sample not valid in shader model lib_6_6(closesthit)'. Set MipValueMode=MipLevel (ConstMipValue=0) on the CubeArray sample node."));
			}
			Report.FailureCode = Report.FailureCodes.Num() > 0 ? Report.FailureCodes[0] : FString();
			Report.bPassed = Report.FailureCodes.IsEmpty();
			Report.SummaryLog = FString::Printf(
				TEXT("[AgentDataOptics — LumenLightingHazards] Material %s (%s) | CardSharingActive=%d CpdCollisions=%d CubeArrayOpcode=%d"),
				*Report.TargetName, Report.bPassed ? TEXT("PASS") : *Report.FailureCode,
				Report.bLumenCardSharingActive ? 1 : 0, Report.CardSharingCpdCollisionCount, Report.HwrtCubeArrayOpcodeMaterialCount);
			return Report;
		}

		UWorld* World = LumenHazardsDetail::ResolveTargetWorld(TargetWorldOrActorOrMaterial);
		if (!World)
		{
			Report.FailureCode = TEXT("LUMEN_HAZARDS_INVALID_TARGET");
			Report.FailureCodes.Add(Report.FailureCode);
			Report.SummaryLog = TEXT("[AgentDataOptics — LumenLightingHazards] Failed: could not resolve UWorld from TargetWorldOrActorOrMaterial.");
			return Report;
		}

		AActor* SingleActor = Cast<AActor>(TargetWorldOrActorOrMaterial);
		UPrimitiveComponent* SingleComp = Cast<UPrimitiveComponent>(TargetWorldOrActorOrMaterial);
		ULightComponent* SingleLight = Cast<ULightComponent>(TargetWorldOrActorOrMaterial);
		USkyLightComponent* SingleSkyLight = Cast<USkyLightComponent>(TargetWorldOrActorOrMaterial);
		const bool bIsWholeWorldTarget = (TargetWorldOrActorOrMaterial == nullptr || Cast<UWorld>(TargetWorldOrActorOrMaterial) != nullptr);
		if (!bIsWholeWorldTarget && !SingleActor && !SingleComp && !SingleLight && !SingleSkyLight)
		{
			Report.FailureCode = TEXT("LUMEN_HAZARDS_INVALID_TARGET");
			Report.FailureCodes.Add(Report.FailureCode);
			Report.SummaryLog = FString::Printf(
				TEXT("[AgentDataOptics — LumenLightingHazards] Failed: unsupported target object '%s' (expected UWorld, AActor, UPrimitiveComponent, ULightComponent, USkyLightComponent, or UMaterialInterface)."),
				*TargetWorldOrActorOrMaterial->GetName());
			return Report;
		}
		Report.TargetName = SingleComp
			? SingleComp->GetName()
			: (SingleLight ? SingleLight->GetName() : (SingleSkyLight ? SingleSkyLight->GetName() : (SingleActor ? SingleActor->GetName() : World->GetName())));

		// Compute target spatial bounds so local (bUnbound == false) PostProcessVolumes only affect targets they encompass.
		bool bHasTargetBounds = false;
		FVector TargetBoundsCenter = FVector::ZeroVector;
		float TargetBoundsRadius = 0.0f;
		if (SingleComp)
		{
			bHasTargetBounds = true;
			TargetBoundsCenter = SingleComp->Bounds.Origin;
			TargetBoundsRadius = static_cast<float>(SingleComp->Bounds.SphereRadius);
		}
		else if (SingleLight)
		{
			bHasTargetBounds = true;
			TargetBoundsCenter = SingleLight->GetComponentLocation();
		}
		else if (SingleSkyLight)
		{
			bHasTargetBounds = true;
			TargetBoundsCenter = SingleSkyLight->GetComponentLocation();
		}
		else if (SingleActor)
		{
			const APostProcessVolume* TargetAsPpv = Cast<APostProcessVolume>(SingleActor);
			if (!TargetAsPpv || TargetAsPpv->bUnbound == 0)
			{
				FVector Origin = FVector::ZeroVector;
				FVector Extent = FVector::ZeroVector;
				SingleActor->GetActorBounds(/*bOnlyCollidingComponents=*/false, Origin, Extent);
				bHasTargetBounds = true;
				if (!Extent.IsNearlyZero())
				{
					TargetBoundsCenter = Origin;
					TargetBoundsRadius = static_cast<float>(Extent.Size());
				}
				else
				{
					TargetBoundsCenter = SingleActor->GetActorLocation();
				}
			}
		}

		// Check PostProcessVolumes in world for LumenMaxRefractionBounces > 0, LumenRayLightingMode HitLighting overrides,
		// MegaLights PPV overrides, and UE-327117 Local Exposure PreExposure swings.
		const APostProcessVolume* SinglePpv = Cast<APostProcessVolume>(SingleActor);
		const bool bAuditAllWorldPpvs = bIsWholeWorldTarget;
		bool bHasPpvRefractionBouncesOverride = false;
		int32 PpvRefractionBouncesValue = EffectiveMaxRefractionBounces;
		float BestRefractionBouncesPpvPriority = -FLT_MAX;
		bool bHasPpvHitLightingOverride = false;
		ELumenRayLightingModeOverride PpvHitLightingMode = ELumenRayLightingModeOverride::Default;
		float BestHitLightingPpvPriority = -FLT_MAX;
		bool bHasPpvMegaLightsOverride = false;
		bool bPpvMegaLightsValue = false;
		float BestMegaLightsPpvPriority = -FLT_MAX;
		bool bHasPpvGiMethodOverride = false;
		int32 PpvGiMethodValue = DynamicGiMethod;
		float BestGiMethodPpvPriority = -FLT_MAX;
		bool bHasPpvReflMethodOverride = false;
		int32 PpvReflMethodValue = ReflectionMethod;
		float BestReflMethodPpvPriority = -FLT_MAX;
		for (TActorIterator<APostProcessVolume> It(World); It; ++It)
		{
			APostProcessVolume* PPV = *It;
			if (!PPV || !PPV->GetProperties().bIsEnabled || PPV->BlendWeight <= KINDA_SMALL_NUMBER) continue;
			const FPostProcessSettings& S = PPV->Settings;

			bool bPpvAppliesToRenderScope = false;
			if (PPV == SinglePpv || PPV->bUnbound != 0)
			{
				bPpvAppliesToRenderScope = true;
			}
			else if (!bIsWholeWorldTarget && bHasTargetBounds)
			{
				// UE 5.9 AVolume::EncompassesPoint writes -1.0f when the volume has no collision/brush geometry
				// (see World.cpp DistanceToPoint >= 0 guard), so require DistToPpv >= 0.0f before checking BlendRadius.
				float DistToPpv = -1.0f;
				bPpvAppliesToRenderScope =
					PPV->EncompassesPoint(TargetBoundsCenter, TargetBoundsRadius, &DistToPpv) ||
					(DistToPpv >= 0.0f && PPV->BlendRadius > 0.0f && DistToPpv < TargetBoundsRadius + PPV->BlendRadius);
			}

			if (bPpvAppliesToRenderScope)
			{
				if (S.bOverride_LumenMaxRefractionBounces &&
					(!bHasPpvRefractionBouncesOverride ||
					 PPV->Priority > BestRefractionBouncesPpvPriority ||
					 (PPV->Priority == BestRefractionBouncesPpvPriority && S.LumenMaxRefractionBounces > PpvRefractionBouncesValue)))
				{
					bHasPpvRefractionBouncesOverride = true;
					PpvRefractionBouncesValue = S.LumenMaxRefractionBounces;
					BestRefractionBouncesPpvPriority = PPV->Priority;
				}
				if (S.bOverride_LumenRayLightingMode)
				{
					const bool bThisPpvEnablesHitLighting =
						(S.LumenRayLightingMode == ELumenRayLightingModeOverride::HitLighting ||
						 S.LumenRayLightingMode == ELumenRayLightingModeOverride::HitLightingForReflections ||
						 (S.LumenRayLightingMode == ELumenRayLightingModeOverride::Default && HwrtLightingMode > 0));
					if (!bHasPpvHitLightingOverride ||
						PPV->Priority > BestHitLightingPpvPriority ||
						(PPV->Priority == BestHitLightingPpvPriority && bThisPpvEnablesHitLighting))
					{
						bHasPpvHitLightingOverride = true;
						PpvHitLightingMode = S.LumenRayLightingMode;
						BestHitLightingPpvPriority = PPV->Priority;
					}
				}
				if (S.bOverride_bMegaLights &&
					(!bHasPpvMegaLightsOverride ||
					 PPV->Priority > BestMegaLightsPpvPriority ||
					 (PPV->Priority == BestMegaLightsPpvPriority && S.bMegaLights == 0)))
				{
					bHasPpvMegaLightsOverride = true;
					bPpvMegaLightsValue = (S.bMegaLights != 0);
					BestMegaLightsPpvPriority = PPV->Priority;
				}
				if (S.bOverride_DynamicGlobalIlluminationMethod &&
					(!bHasPpvGiMethodOverride ||
					 PPV->Priority > BestGiMethodPpvPriority ||
					 (PPV->Priority == BestGiMethodPpvPriority && S.DynamicGlobalIlluminationMethod == EDynamicGlobalIlluminationMethod::Lumen)))
				{
					bHasPpvGiMethodOverride = true;
					PpvGiMethodValue = static_cast<int32>(S.DynamicGlobalIlluminationMethod);
					BestGiMethodPpvPriority = PPV->Priority;
				}
				if (S.bOverride_ReflectionMethod &&
					(!bHasPpvReflMethodOverride ||
					 PPV->Priority > BestReflMethodPpvPriority ||
					 (PPV->Priority == BestReflMethodPpvPriority && S.ReflectionMethod == EReflectionMethod::Lumen)))
				{
					bHasPpvReflMethodOverride = true;
					PpvReflMethodValue = static_cast<int32>(S.ReflectionMethod);
					BestReflMethodPpvPriority = PPV->Priority;
				}
			}

			// Scope Local Exposure PPV reporting to full-world audits or when the caller explicitly targeted this PPV.
			if (!bAuditAllWorldPpvs && PPV != SinglePpv) continue;
			if (!bLocalExposureEnabled || PreExposureOverride > 0.0f) continue;

			// UE-327117: Bilateral Local Exposure with aggressive contrast scales or paired with AEM_Manual causes
			// extreme PreExposure jumps (90x-177,000x) in dark scenes or when toggling ShowFlag.VisualizeHDR.
			const ELocalExposureMethod EffectiveLocalMethod = S.bOverride_LocalExposureMethod
				? S.LocalExposureMethod
				: ELocalExposureMethod::Bilateral;
			const float EffShadowContrast = S.bOverride_LocalExposureShadowContrastScale
				? S.LocalExposureShadowContrastScale
				: DefaultLocalExposureShadowContrast;
			const float EffHighlightContrast = S.bOverride_LocalExposureHighlightContrastScale
				? S.LocalExposureHighlightContrastScale
				: DefaultLocalExposureHighlightContrast;
			const bool bContrastModified =
				!FMath::IsNearlyEqual(EffShadowContrast, 1.0f) ||
				!FMath::IsNearlyEqual(EffHighlightContrast, 1.0f) ||
				(S.bOverride_LocalExposureShadowContrastCurve && S.LocalExposureShadowContrastCurve != nullptr) ||
				(S.bOverride_LocalExposureHighlightContrastCurve && S.LocalExposureHighlightContrastCurve != nullptr);
			const bool bExtremeContrast = (EffShadowContrast <= 0.25f) || (EffHighlightContrast <= 0.25f);
			const bool bManualExposure = S.bOverride_AutoExposureMethod
				? (S.AutoExposureMethod == EAutoExposureMethod::AEM_Manual)
				: (bDefaultAutoExposureEnabled && DefaultAutoExposureMethod == static_cast<int32>(EAutoExposureMethod::AEM_Manual));

			if (EffectiveLocalMethod == ELocalExposureMethod::Bilateral && (bExtremeContrast || (bManualExposure && bContrastModified)))
			{
				++Report.LocalExposurePreExposureHazardVolumeCount;
				Report.LocalExposurePreExposureHazardNames.AddUnique(FString::Printf(
					TEXT("%s (Manual=%d, HighlightContrast=%.2f, ShadowContrast=%.2f)"),
					*PPV->GetName(), bManualExposure ? 1 : 0, EffHighlightContrast, EffShadowContrast));
			}
		}

		// Resolve effective GI & Reflection methods after PPV overrides so Lumen hazards gate accurately.
		if (bHasPpvGiMethodOverride)
		{
			DynamicGiMethod = PpvGiMethodValue;
		}
		if (bHasPpvReflMethodOverride)
		{
			ReflectionMethod = PpvReflMethodValue;
		}
		const bool bEffectiveLumenGi = bLumenGiAllowed && (DynamicGiMethod == static_cast<int32>(EDynamicGlobalIlluminationMethod::Lumen));
		const bool bEffectiveLumenReflections = bLumenReflAllowed && (ReflectionMethod == static_cast<int32>(EReflectionMethod::Lumen));
		// UE 5.9 LumenReflections.cpp:790-793 & LumenHardwareRayTracingCommon.cpp:251-255:
		// Standalone Lumen Reflections requires HWRT + HitLighting.Allowed and unconditionally forces HitLightingForReflections ON.
		const bool bStandaloneLumenReflections = !bEffectiveLumenGi && bEffectiveLumenReflections &&
			bRayTracingRuntimeEnabled && bLumenHwrtCVar && bHitLightingAllowed;
		const bool bEffectiveAnyLumen = (bEffectiveLumenGi || bStandaloneLumenReflections);
		// UE 5.9 LumenSceneRendering.cpp:2185-2191: Surface Cache card sharing requires Lumen Diffuse GI.
		Report.bLumenCardSharingActive = (bCardSharingCvarsActive && bEffectiveLumenGi);
		Report.bLumenHardwareRayTracingActive = (bRayTracingRuntimeEnabled && bEffectiveAnyLumen && bLumenHwrtCVar);

		// Match UE 5.9 LumenReflections::GetMaxRefractionBounces: PPV only applies when the CVar is <= 0.
		if (EffectiveMaxRefractionBounces <= 0 && bHasPpvRefractionBouncesOverride)
		{
			EffectiveMaxRefractionBounces = PpvRefractionBouncesValue;
		}
		// Split GI vs Reflections Hit Lighting per UE 5.9 LumenHardwareRayTracingCommon.cpp:37-43:
		// LightingMode 1 = HitLighting (GI + Reflections), LightingMode 2 = HitLightingForReflections (Reflections only).
		bool bEffectiveGiHitLightingMode = (HwrtLightingMode == 1);
		bool bEffectiveReflHitLightingMode = (HwrtLightingMode == 1 || HwrtLightingMode == 2);
		if (bHasPpvHitLightingOverride)
		{
			if (PpvHitLightingMode == ELumenRayLightingModeOverride::SurfaceCache)
			{
				bEffectiveGiHitLightingMode = false;
				bEffectiveReflHitLightingMode = false;
			}
			else if (PpvHitLightingMode == ELumenRayLightingModeOverride::HitLighting)
			{
				bEffectiveGiHitLightingMode = true;
				bEffectiveReflHitLightingMode = true;
			}
			else if (PpvHitLightingMode == ELumenRayLightingModeOverride::HitLightingForReflections)
			{
				bEffectiveGiHitLightingMode = false;
				bEffectiveReflHitLightingMode = true;
			}
		}
		const bool bEffectiveGiHitLighting = bEffectiveLumenGi && Report.bLumenHardwareRayTracingActive && bHitLightingAllowed && bEffectiveGiHitLightingMode;
		const bool bEffectiveReflHitLighting = bEffectiveLumenReflections && Report.bLumenHardwareRayTracingActive && (
			bStandaloneLumenReflections ||
			(bHitLightingAllowed && bEffectiveReflHitLightingMode) ||
			bReflHitLightingCVar);
		Report.bLumenHitLightingActive = (bEffectiveGiHitLighting || bEffectiveReflHitLighting);
		const bool bMegaLightsActive = bMegaLightsSupported && bMegaLightsAllowed &&
			(bHasPpvMegaLightsOverride ? bPpvMegaLightsValue : bMegaLightsProjectEnabled);

		TArray<UPrimitiveComponent*> Prims;
		TArray<UPrimitiveComponent*> GroomCrashCandidates;
		TArray<ULightComponent*> Lights;
		TArray<USkyLightComponent*> SkyLights;
		TArray<AActor*> LandscapeActors;
		TArray<UPrimitiveComponent*> LandscapeComponents;

		auto CollectFromActor = [&](AActor* Actor)
		{
			if (!Actor) return;
			// Collect Groom RDG crash-hazard candidates even on hidden/unregistered actors/components before visibility early-out!
			TArray<UPrimitiveComponent*> AllActorPrims;
			Actor->GetComponents<UPrimitiveComponent>(AllActorPrims);
			for (UPrimitiveComponent* P : AllActorPrims)
			{
				if (LumenHazardsDetail::IsGroomComponentEligibleForZeroRbfCrashAudit(P))
				{
					GroomCrashCandidates.AddUnique(P);
				}
			}

			if (Actor->IsHidden()) return;
#if WITH_EDITOR
			if (Actor->IsHiddenEd()) return;
#endif
			const FString ClassName = Actor->GetClass() ? Actor->GetClass()->GetName() : FString();
			if (ClassName.Contains(TEXT("Landscape"), ESearchCase::IgnoreCase))
			{
				LandscapeActors.AddUnique(Actor);
			}
			for (UPrimitiveComponent* P : AllActorPrims)
			{
				if (!LumenHazardsDetail::IsComponentEligibleForLumenHazardAudit(P)) continue;
				Prims.AddUnique(P);
				if (P->GetClass() && P->GetClass()->GetName().Contains(TEXT("LandscapeComponent"), ESearchCase::IgnoreCase))
				{
					LandscapeComponents.AddUnique(P);
				}
			}
			TArray<ULightComponent*> ActorLights;
			Actor->GetComponents<ULightComponent>(ActorLights);
			for (ULightComponent* L : ActorLights)
			{
				if (!L || !L->IsRegistered() || !L->IsVisible() || L->bHiddenInGame || L->IsEditorOnly()) continue;
				Lights.AddUnique(L);
			}
			TArray<USkyLightComponent*> ActorSkyLights;
			Actor->GetComponents<USkyLightComponent>(ActorSkyLights);
			for (USkyLightComponent* SL : ActorSkyLights)
			{
				if (!SL || !SL->IsRegistered() || !SL->IsVisible() || SL->bHiddenInGame || SL->IsEditorOnly()) continue;
				SkyLights.AddUnique(SL);
			}
		};

		if (SingleComp)
		{
			if (LumenHazardsDetail::IsGroomComponentEligibleForZeroRbfCrashAudit(SingleComp))
			{
				GroomCrashCandidates.AddUnique(SingleComp);
			}
			if (LumenHazardsDetail::IsComponentEligibleForLumenHazardAudit(SingleComp))
			{
				Prims.Add(SingleComp);
				const FString CompCls = SingleComp->GetClass() ? SingleComp->GetClass()->GetName() : FString();
				AActor* CompOwner = SingleComp->GetOwner();
				const FString OwnerCls = (CompOwner && CompOwner->GetClass()) ? CompOwner->GetClass()->GetName() : FString();
				if (CompCls.Contains(TEXT("LandscapeComponent"), ESearchCase::IgnoreCase))
				{
					LandscapeComponents.AddUnique(SingleComp);
					if (CompOwner && OwnerCls.Contains(TEXT("Landscape"), ESearchCase::IgnoreCase))
					{
						LandscapeActors.AddUnique(CompOwner);
					}
				}
				else if (CompOwner && OwnerCls.Contains(TEXT("Landscape"), ESearchCase::IgnoreCase))
				{
					LandscapeActors.AddUnique(CompOwner);
				}
			}
		}
		else if (SingleLight)
		{
			if (SingleLight->IsRegistered() && SingleLight->IsVisible() && !SingleLight->bHiddenInGame && !SingleLight->IsEditorOnly())
			{
				Lights.Add(SingleLight);
			}
		}
		else if (SingleSkyLight)
		{
			if (SingleSkyLight->IsRegistered() && SingleSkyLight->IsVisible() && !SingleSkyLight->bHiddenInGame && !SingleSkyLight->IsEditorOnly())
			{
				SkyLights.Add(SingleSkyLight);
			}
		}
		else if (SingleActor)
		{
			CollectFromActor(SingleActor);
		}
		else
		{
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				CollectFromActor(*It);
			}
		}

		Report.InspectedPrimitiveCount = Prims.Num();
		Report.InspectedLightCount = Lights.Num();

		TSet<const UMaterialInterface*> UniqueMaterials;
		bool bHasNonBackfaceCulledRtMaterial = false;
		FBox ScenePrimBounds(ForceInit);
		auto AccumulateSceneBounds = [&](const UPrimitiveComponent* P)
		{
			if (!P) return;
			const FBoxSphereBounds& B = P->Bounds;
			if (B.SphereRadius <= KINDA_SMALL_NUMBER || B.Origin.ContainsNaN() || B.BoxExtent.ContainsNaN()) return;
			const FString OwnerName = P->GetOwner() ? P->GetOwner()->GetName() : FString();
			FString OwnerActorLabel;
#if WITH_EDITOR
			if (P->GetOwner()) OwnerActorLabel = P->GetOwner()->GetActorLabel();
#endif
			if (LumenHazardsDetail::IsSkyOrBackdropDomeName(P->GetName()) ||
				LumenHazardsDetail::IsSkyOrBackdropDomeName(OwnerName) ||
				(!OwnerActorLabel.IsEmpty() && LumenHazardsDetail::IsSkyOrBackdropDomeName(OwnerActorLabel)))
			{
				return;
			}
			if (const UStaticMeshComponent* SMC = Cast<UStaticMeshComponent>(P))
			{
				if (SMC->GetStaticMesh() && LumenHazardsDetail::IsSkyOrBackdropDomeName(SMC->GetStaticMesh()->GetName()))
				{
					return;
				}
			}
			// Exclude giant non-shadow-casting sky domes/enclosures that would inflate scene reach artificially.
			if (!P->CastShadow && B.SphereRadius > 20000.0)
			{
				return;
			}
			ScenePrimBounds += B.GetBox();
		};

		for (UPrimitiveComponent* P : Prims)
		{
			const FString OwnerName = P->GetOwner() ? P->GetOwner()->GetName() : TEXT("Component");
			const FString CompLabel = FString::Printf(TEXT("%s.%s"), *OwnerName, *P->GetName());
			AccumulateSceneBounds(P);

			// 5. Niagara Mesh Particles + CastShadow under HWRT (SceneInstanceIndexToMeshCardsIndexBuffer aliasing)
			const FString CompClassName = P->GetClass() ? P->GetClass()->GetName() : FString();
			if (Report.bLumenHardwareRayTracingActive && P->CastShadow && CompClassName.Contains(TEXT("NiagaraComponent"), ESearchCase::IgnoreCase))
			{
				++Report.NiagaraHwrtShadowAliasComponentCount;
				Report.NiagaraHwrtShadowAliasNames.AddUnique(CompLabel);
			}

			// 7. UE-238815: WaterBodyInfoMeshComponent / WaterBodyStaticMeshComponent casting static shadows
			if (bAllowStaticLighting && P->Mobility != EComponentMobility::Movable &&
				(CompClassName.Contains(TEXT("WaterBodyInfoMeshComponent"), ESearchCase::IgnoreCase) ||
				 CompClassName.Contains(TEXT("WaterBodyStaticMeshComponent"), ESearchCase::IgnoreCase)) &&
				P->CastShadow && P->bCastStaticShadow)
			{
				++Report.WaterBodyStaticShadowComponentCount;
				Report.WaterBodyStaticShadowNames.AddUnique(CompLabel);
			}

			const bool bIsNanite = LumenHazardsDetail::IsPrimitiveNaniteEnabled(P);

			// 8. UE-328823: Nanite Skeletal Mesh with ShadowCacheInvalidationBehavior = Rigid or Static under VSM
			if (bVsmEnabled && bVsmCacheEnabled && bIsNanite && P->CastShadow && P->bCastDynamicShadow &&
				Cast<USkinnedMeshComponent>(P) != nullptr &&
				(P->ShadowCacheInvalidationBehavior == EShadowCacheInvalidationBehavior::Rigid ||
				 P->ShadowCacheInvalidationBehavior == EShadowCacheInvalidationBehavior::Static))
			{
				++Report.VsmNaniteSkinnedRigidComponentCount;
				Report.VsmNaniteSkinnedRigidNames.AddUnique(CompLabel);
			}

			// 9. UE-384626: Non-Nanite shadow casters while r.Shadow.Virtual.NonNanite.IncludeInCoarsePages == 0
			if (bVsmEnabled && bVsmCacheEnabled && !bVsmNonNaniteCoarse && !bIsNanite && P->CastShadow && P->bCastDynamicShadow &&
				Cast<UMeshComponent>(P) != nullptr)
			{
				++Report.VsmNonNaniteGhostShadowComponentCount;
				Report.VsmNonNaniteGhostShadowNames.AddUnique(CompLabel);
			}

			// 14. Floating TextRenderComponent / WidgetComponent casting dynamic/Lumen shadows onto characters/floors.
			if (P->CastShadow &&
				(CompClassName.Contains(TEXT("TextRenderComponent"), ESearchCase::IgnoreCase) ||
				 CompClassName.Contains(TEXT("WidgetComponent"), ESearchCase::IgnoreCase)))
			{
				++Report.FloatingDebugTextOrWidgetShadowCount;
				Report.FloatingDebugTextOrWidgetShadowNames.AddUnique(CompLabel);
			}

			// 15. Skinned-Nanite + BLEND_Masked + MorphTargets D3D12 RHIThread crash risk, Dynamic BLEND_Masked follower HWRT Persistent-SBT risk,
			//     and < 5 cm conformal follower VSM self-shadow grazing diamond risk.
			if (USkinnedMeshComponent* SkinnedP = Cast<USkinnedMeshComponent>(P))
			{
				const USkeletalMesh* SkelAsset = Cast<USkeletalMesh>(SkinnedP->GetSkinnedAsset());
				const bool bHasMorphTargets = (SkelAsset != nullptr && SkelAsset->GetMorphTargets().Num() > 0);
				const USkeletalMeshComponent* SkelCompP = Cast<USkeletalMeshComponent>(SkinnedP);
				const bool bHasActiveCloth = IsChaosClothComponent(SkinnedP) ||
					(SkelCompP != nullptr && !SkelCompP->bDisableClothSimulation && SkelAsset != nullptr && SkelAsset->GetMeshClothingAssets().Num() > 0);
				const bool bIsFollower = SkinnedP->LeaderPoseComponent.IsValid() || IsChaosClothComponent(SkinnedP);

				bool bUsesAnyMaskedMat = false;
				for (int32 SlotIdx = 0; SlotIdx < P->GetNumMaterials(); ++SlotIdx)
				{
					if (UMaterialInterface* SlotMat = P->GetMaterial(SlotIdx); SlotMat && SlotMat->GetBlendMode() == BLEND_Masked)
					{
						bUsesAnyMaskedMat = true;
						break;
					}
				}

				if (bIsNanite && bUsesAnyMaskedMat && bHasMorphTargets)
				{
					++Report.SkinnedNaniteMaskedMorphCrashCount;
					Report.SkinnedNaniteMaskedMorphCrashNames.AddUnique(CompLabel);
				}
				if (bRayTracingRuntimeEnabled && bUsesAnyMaskedMat && (bIsFollower || bHasActiveCloth || bHasMorphTargets))
				{
					++Report.DynamicMaskedFollowerHwrtSbtCount;
					Report.DynamicMaskedFollowerHwrtSbtNames.AddUnique(CompLabel);
				}

				if (bVsmEnabled && SkinnedP->CastShadow && SkinnedP->bCastDynamicShadow && SkinnedP->LeaderPoseComponent.IsValid())
				{
					const USkinnedMeshComponent* Leader = SkinnedP->LeaderPoseComponent.Get();
					if (Leader && Leader->CastShadow && ClassifyComponentLayerRank(SkinnedP) > 0)
					{
						const FBox FB = SkinnedP->Bounds.GetBox();
						const FBox LB = Leader->Bounds.GetBox();
						if (FB.IsValid && LB.IsValid && LB.ExpandBy(5.0).Intersect(FB))
						{
							const FVector Excess = (FB.GetExtent() - LB.GetExtent()).ComponentMax(FVector::ZeroVector);
							// Conformal garment/bodysuit sitting within <= 5 cm of shadow-casting leader body on ALL axes triggers VSM grazing self-shadow diamonds
							// (Excess.GetMax() <= 5.0 excludes wide capes/ballgowns whose vertical extent is shorter than full body height).
							if (Excess.GetMax() <= 5.0)
							{
								++Report.ConformalFollowerVsmSelfShadowCount;
								Report.ConformalFollowerVsmSelfShadowNames.AddUnique(CompLabel);
							}
						}
					}
				}
			}

			// 16. Read-only UMaterial::GetUsageByFlag pre-flight audit (zero CheckMaterialUsage/SetMaterialUsage mutation!).
			// Always run on all non-default materials rather than gating behind CheckComponentHasFallbackOrInvalidMaterial,
			// which does not check MATUSAGE_MorphTargets, MATUSAGE_Nanite, MATUSAGE_InstancedStaticMeshes, or MATUSAGE_GeometryCollections.
			{
				const UMaterial* DefaultSurf = UMaterial::GetDefaultMaterial(MD_Surface);
				const UClass* NativeGroomCls = FindFirstObject<UClass>(TEXT("GroomComponent"), EFindFirstObjectOptions::NativeFirst);
				const bool bIsGroomComp = (NativeGroomCls && P->IsA(NativeGroomCls)) ||
					CompClassName.Contains(TEXT("GroomComponent"), ESearchCase::IgnoreCase);

				// Precompute active-LOD cloth & active-morph material slots on USkinnedMeshComponent so MATUSAGE_Clothing and
				// MATUSAGE_MorphTargets are ONLY required on sections actually affected on ActiveLod!
				TSet<int32> ClothMaterialSlots;
				TSet<int32> MorphMaterialSlots;
				bool bUsesDeformerOnActiveLod = false;
				if (const USkinnedMeshComponent* SkP = Cast<USkinnedMeshComponent>(P))
				{
					int32 ActiveLod = 0;
					const USkinnedAsset* SkAsset = SkP->GetSkinnedAsset();
					if (const FSkeletalMeshRenderData* SkRD = SkP->GetSkeletalMeshRenderData(); SkRD && SkRD->LODRenderData.Num() > 0)
					{
						const int32 MaxLod = SkRD->LODRenderData.Num() - 1;
						const int32 ForcedOneBased = SkP->GetForcedLOD();
						ActiveLod = (ForcedOneBased > 0)
							? FMath::Clamp(ForcedOneBased - 1, 0, MaxLod)
							: FMath::Clamp(SkP->GetPredictedLODLevel(), 0, MaxLod);
						const FSkeletalMeshLODRenderData& LodRD = SkRD->LODRenderData[ActiveLod];
						const FSkeletalMeshLODInfo* LodInfo = SkAsset ? SkAsset->GetLODInfo(ActiveLod) : nullptr;
						auto MapSectionToMatSlot = [&](int32 SecIdx) -> int32
						{
							if (!LodRD.RenderSections.IsValidIndex(SecIdx)) return INDEX_NONE;
							int32 MappedSlot = LodRD.RenderSections[SecIdx].MaterialIndex;
							if (LodInfo && LodInfo->LODMaterialMap.IsValidIndex(SecIdx) && LodInfo->LODMaterialMap[SecIdx] != INDEX_NONE)
							{
								MappedSlot = LodInfo->LODMaterialMap[SecIdx];
							}
							return MappedSlot;
						};
						for (int32 SecIdx = 0; SecIdx < LodRD.RenderSections.Num(); ++SecIdx)
						{
							const FSkelMeshRenderSection& Sec = LodRD.RenderSections[SecIdx];
							if (!Sec.bDisabled && Sec.HasClothingData())
							{
								ClothMaterialSlots.Add(MapSectionToMatSlot(SecIdx));
							}
						}
						if (const USkeletalMesh* SkMeshForMorph = Cast<USkeletalMesh>(SkAsset))
						{
							TSet<const UMorphTarget*> ActiveNonZeroMorphs;
							for (const TPair<const UMorphTarget*, int32>& ActiveKV : SkP->ActiveMorphTargets)
							{
								if (ActiveKV.Key && (!SkP->MorphTargetWeights.IsValidIndex(ActiveKV.Value) ||
									FMath::Abs(SkP->MorphTargetWeights[ActiveKV.Value]) > 1.0e-4f))
								{
									ActiveNonZeroMorphs.Add(ActiveKV.Key);
								}
							}
							if (const USkeletalMeshComponent* SkC = Cast<USkeletalMeshComponent>(SkP))
							{
								for (const TPair<FName, float>& MorphKV : SkC->GetMorphTargetCurves())
								{
									if (FMath::Abs(MorphKV.Value) > 1.0e-4f)
									{
										const UMorphTarget* FoundMT = const_cast<USkeletalMesh*>(SkMeshForMorph)->FindMorphTarget(MorphKV.Key);
										if (!FoundMT)
										{
											// UE 5.9 RegisterMorphTarget(..., bInvalidateRenderData=false) appends to GetMorphTargets()
											// without populating MorphTargetIndexMap until InitMorphTargets() runs (SkeletalMesh.cpp:4943-5028).
											for (const TObjectPtr<UMorphTarget>& CandMT : SkMeshForMorph->GetMorphTargets())
											{
												if (CandMT && CandMT->GetFName() == MorphKV.Key)
												{
													FoundMT = CandMT.Get();
													break;
												}
											}
										}
										if (FoundMT)
										{
											ActiveNonZeroMorphs.Add(FoundMT);
										}
									}
								}
							}
							for (const UMorphTarget* MT : ActiveNonZeroMorphs)
							{
								if (!MT || !MT->HasDataForLOD(ActiveLod)) continue;
								const TArray<FMorphTargetLODModel>& MorphLods = MT->GetMorphLODModels();
								if (MorphLods.IsValidIndex(ActiveLod) && MorphLods[ActiveLod].SectionIndices.Num() > 0)
								{
									for (int32 SecIdx : MorphLods[ActiveLod].SectionIndices)
									{
										if (LodRD.RenderSections.IsValidIndex(SecIdx) && !LodRD.RenderSections[SecIdx].bDisabled)
										{
											MorphMaterialSlots.Add(MapSectionToMatSlot(SecIdx));
										}
									}
								}
								else
								{
									for (int32 SecIdx = 0; SecIdx < LodRD.RenderSections.Num(); ++SecIdx)
									{
										if (!LodRD.RenderSections[SecIdx].bDisabled)
										{
											MorphMaterialSlots.Add(MapSectionToMatSlot(SecIdx));
										}
									}
								}
							}
						}
					}
					// Match UE 5.9 SkeletalMeshSceneProxy.cpp:245 (LODs above MeshDeformerMaxLOD use GPUSkin/LBS and require MATUSAGE_SkeletalMesh).
					bUsesDeformerOnActiveLod = (SkP->GetMeshDeformerInstanceForLOD(ActiveLod) != nullptr);
				}

				// Safely reflect UGroomAsset::HairGroupsMaterials (never call virtual UGroomComponent::GetMaterial, which
				// indexes HairGroupsPlatformData unchecked and substitutes Strands_DefaultMaterial!).
				TArray<UMaterialInterface*> GroomRawMats;
				bool bHasGroomRawMats = false;
				if (bIsGroomComp && P->GetClass())
				{
					UObject* GroomAssetObj = nullptr;
					if (const FObjectPropertyBase* GAProp = CastField<FObjectPropertyBase>(P->GetClass()->FindPropertyByName(TEXT("GroomAsset"))))
					{
						GroomAssetObj = GAProp->GetObjectPropertyValue_InContainer(P);
					}
					if (!GroomAssetObj)
					{
						if (const FObjectPropertyBase* GAPend = CastField<FObjectPropertyBase>(P->GetClass()->FindPropertyByName(TEXT("GroomAssetBeingLoaded"))))
						{
							GroomAssetObj = GAPend->GetObjectPropertyValue_InContainer(P);
						}
					}
					if (GroomAssetObj && GroomAssetObj->GetClass())
					{
						const FArrayProperty* HairMatsProp = CastField<FArrayProperty>(GroomAssetObj->GetClass()->FindPropertyByName(TEXT("HairGroupsMaterials")));
						const FStructProperty* HairMatStruct = HairMatsProp ? CastField<FStructProperty>(HairMatsProp->Inner) : nullptr;
						const FObjectPropertyBase* MatObjProp = (HairMatStruct && HairMatStruct->Struct)
							? CastField<FObjectPropertyBase>(HairMatStruct->Struct->FindPropertyByName(TEXT("Material")))
							: nullptr;
						if (HairMatsProp && HairMatStruct && MatObjProp)
						{
							bHasGroomRawMats = true;
							FScriptArrayHelper Arr(HairMatsProp, HairMatsProp->ContainerPtrToValuePtr<void>(GroomAssetObj));
							for (int32 m = 0; m < Arr.Num(); ++m)
							{
								const void* Elem = Arr.GetRawPtr(m);
								GroomRawMats.Add(Elem ? Cast<UMaterialInterface>(MatObjProp->GetObjectPropertyValue_InContainer(Elem)) : nullptr);
							}
						}
					}
				}

				const int32 NumAuditSlots = bIsGroomComp
					? (bHasGroomRawMats ? FMath::Max(GroomRawMats.Num(), 1) : 0)
					: P->GetNumMaterials();
				for (int32 SlotIdx = 0; SlotIdx < NumAuditSlots; ++SlotIdx)
				{
					UMaterialInterface* SlotMat = nullptr;
					if (bIsGroomComp)
					{
						if (const UMeshComponent* MC = Cast<UMeshComponent>(P); MC && MC->OverrideMaterials.IsValidIndex(SlotIdx))
						{
							SlotMat = MC->OverrideMaterials[SlotIdx];
						}
						if (!SlotMat && GroomRawMats.IsValidIndex(SlotIdx))
						{
							SlotMat = GroomRawMats[SlotIdx];
						}
					}
					else
					{
						SlotMat = P->GetMaterial(SlotIdx);
					}
					const UMaterial* BaseMat = SlotMat ? SlotMat->GetMaterial() : nullptr;
					if (!BaseMat || BaseMat->bUsedAsSpecialEngineMaterial ||
						BaseMat == DefaultSurf || BaseMat->GetName().Contains(TEXT("WorldGridMaterial")))
					{
						continue;
					}
					TArray<FString, TInlineAllocator<4>> MissingFlags;
					if (const USkinnedMeshComponent* SkP = Cast<USkinnedMeshComponent>(P))
					{
						const EMaterialUsage ReqSk = bUsesDeformerOnActiveLod ? MATUSAGE_MeshDeformer : MATUSAGE_SkeletalMesh;
						if (!BaseMat->GetUsageByFlag(ReqSk))
						{
							MissingFlags.Add(bUsesDeformerOnActiveLod ? TEXT("MATUSAGE_MeshDeformer") : TEXT("MATUSAGE_SkeletalMesh"));
						}
						if (bIsNanite && !BaseMat->GetUsageByFlag(MATUSAGE_Nanite))
						{
							MissingFlags.Add(TEXT("MATUSAGE_Nanite"));
						}
						if (const USkeletalMesh* SkA = Cast<USkeletalMesh>(SkP->GetSkinnedAsset()))
						{
							// UE 5.9 SkinnedMeshComponent.cpp:604-642 & SkeletalMeshSceneProxy.cpp:1846 skip MATUSAGE_MorphTargets on Nanite meshes
							// and only require it on sections referenced by active non-zero MorphTargets.
							if (!bIsNanite && MorphMaterialSlots.Contains(SlotIdx) && !BaseMat->GetUsageByFlag(MATUSAGE_MorphTargets))
							{
								MissingFlags.Add(TEXT("MATUSAGE_MorphTargets"));
							}
							if (ClothMaterialSlots.Contains(SlotIdx) && !BaseMat->GetUsageByFlag(MATUSAGE_Clothing))
							{
								MissingFlags.Add(TEXT("MATUSAGE_Clothing"));
							}
						}
					}
					else if (bIsGroomComp)
					{
						if (DoesGroomComponentMaterialSlotRequireStrandsUsage(P, SlotIdx) && !BaseMat->GetUsageByFlag(MATUSAGE_HairStrands))
						{
							MissingFlags.Add(TEXT("MATUSAGE_HairStrands"));
						}
					}
					else if (const UStaticMeshComponent* SMC = Cast<UStaticMeshComponent>(P))
					{
						const UStaticMesh* SM = SMC->GetStaticMesh();
						bool bDisplayNaniteFallback = false;
#if WITH_EDITORONLY_DATA
						bDisplayNaniteFallback = SMC->IsDisplayNaniteFallbackMesh();
#endif
						static IConsoleVariable* const NaniteAllowTransCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Nanite.AllowTranslucency"));
						const bool bNaniteAllowTrans = (NaniteAllowTransCVar && NaniteAllowTransCVar->GetInt() != 0);
						const EBlendMode SlotBlend = SlotMat->GetBlendMode();
						const bool bSlotBlendSupportedByNanite = (SlotBlend == BLEND_Opaque || SlotBlend == BLEND_Masked || bNaniteAllowTrans) &&
							!SlotMat->GetShadingModels().HasShadingModel(MSM_SingleLayerWater);
						const bool bSlotUsesNaniteProxy = (SMC->GetSceneProxy() != nullptr)
							? SMC->GetSceneProxy()->IsNaniteMesh()
							: (bIsNanite && SM != nullptr && SM->HasValidNaniteData() &&
							   !SMC->bDisallowNanite && !SMC->IsForceDisableNanite() && !bDisplayNaniteFallback && bSlotBlendSupportedByNanite);
						if (bSlotUsesNaniteProxy)
						{
							if (!BaseMat->GetUsageByFlag(MATUSAGE_Nanite))
							{
								MissingFlags.Add(TEXT("MATUSAGE_Nanite"));
							}
						}
						else if (!BaseMat->GetUsageByFlag(MATUSAGE_StaticMesh))
						{
							MissingFlags.Add(TEXT("MATUSAGE_StaticMesh"));
						}
						if (Cast<UInstancedStaticMeshComponent>(P) != nullptr && !BaseMat->GetUsageByFlag(MATUSAGE_InstancedStaticMeshes))
						{
							MissingFlags.Add(TEXT("MATUSAGE_InstancedStaticMeshes"));
						}
					}
					else if (CompClassName.Contains(TEXT("GeometryCollectionComponent"), ESearchCase::IgnoreCase))
					{
						if (!BaseMat->GetUsageByFlag(MATUSAGE_GeometryCollections))
						{
							MissingFlags.Add(TEXT("MATUSAGE_GeometryCollections"));
						}
					}
					else if (bIsNanite && !BaseMat->GetUsageByFlag(MATUSAGE_Nanite))
					{
						MissingFlags.Add(TEXT("MATUSAGE_Nanite"));
					}

					if (MissingFlags.Num() > 0)
					{
						++Report.MissingMaterialUsageFlagCount;
						Report.MissingMaterialUsageFlagNames.AddUnique(FString::Printf(
							TEXT("%s [%s missing %s]"),
							*CompLabel, *SlotMat->GetName(), *FString::Join(MissingFlags, TEXT("+"))));
					}
				}
			}

			// 6. Unlit backdrop casting shadows or counted in distance field lighting
			{
				FLightingBackdrop Backdrop;
				if (LumenLookdevDetail::FindLightingBackdrop(Cast<UStaticMeshComponent>(P), Backdrop))
				{
					Report.ShadowCastingBackdropCount += Backdrop.bCastsShadow ? 1 : 0;
					Report.DistanceFieldBackdropCount += Backdrop.bInDistanceFieldLighting ? 1 : 0;
					Report.Backdrops.Add(MoveTemp(Backdrop));
				}
			}

			const int32 NumMats = P->GetNumMaterials();
			bool bCompHitCpdCollision = false;
			for (int32 SlotIdx = 0; SlotIdx < NumMats; ++SlotIdx)
			{
				UMaterialInterface* Mat = P->GetMaterial(SlotIdx);
				if (!Mat) continue;
				UniqueMaterials.Add(Mat);

				// 1. UE-313528: Nanite + Lumen Card Sharing + Custom Primitive Data
				if (bIsNanite && Report.bLumenCardSharingActive && LumenHazardsDetail::IsMaterialAffectedByCardSharingCpdBug(Mat))
				{
					// Cross-check live Nanite SceneProxy when present: if upstream UE-313528 PR is already patched in the engine,
					// SceneProxy->IsCompatibleWithLumenCardSharing() will be false and we won't false-positive!
					if (LumenHazardsDetail::DoesLiveProxyConfirmCardSharingCollision(P))
					{
						bCompHitCpdCollision = true;
						Report.CardSharingCpdOffendingMaterials.AddUnique(Mat->GetPathName());
					}
				}

				// 2. HWRT Reflections HitLighting + MaxRefractionBounces > 0 + BLEND_Masked phantom camera-origin ray / 2x sky bug
				//    (LumenReflectionHardwareRayTracing.cpp:536,654 only executes when Lumen Reflections uses Hit Lighting).
				if (Mat->GetBlendMode() == BLEND_Masked)
				{
					if (bEffectiveReflHitLighting && bRefractionEnabledForProject && EffectiveMaxRefractionBounces > 0)
					{
						Report.bHwrtMaskedRefractionPhantomRayRisk = true;
						Report.MaskedRefractionHazardNames.AddUnique(FString::Printf(TEXT("%s [%s]"), *CompLabel, *Mat->GetName()));
					}
				}

				// 10. UE-263190: TextureSampleParameterCubeArray with MipValueMode=None under HWRT fails DXR closesthit compile
				if (bRayTracingProjectEnabled && LumenHazardsDetail::MaterialHasCubeArraySampleWithoutExplicitMip(Mat))
				{
					Report.HwrtCubeArrayOpcodeMaterialNames.AddUnique(Mat->GetPathName());
				}

				if (LumenHazardsDetail::IsShadingModelNonBackfaceCulledInRtShadows(Mat))
				{
					bHasNonBackfaceCulledRtMaterial = true;
				}
			}
			if (bCompHitCpdCollision)
			{
				++Report.CardSharingCpdCollisionCount;
				Report.CardSharingCpdOffendingComponents.AddUnique(CompLabel);
			}
		}

		Report.InspectedMaterialCount = UniqueMaterials.Num();
		Report.MaskedRefractionHazardMaterialCount = Report.MaskedRefractionHazardNames.Num();
		Report.HwrtCubeArrayOpcodeMaterialCount = Report.HwrtCubeArrayOpcodeMaterialNames.Num();

		// When auditing a single light actor or light component, compute scene reach across the world's
		// primitives so UE-351204 reach isn't truncated to the lamp fixture's own bounds.
		if (!Lights.IsEmpty() && !bIsWholeWorldTarget)
		{
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				AActor* A = *It;
				if (!A || A->IsHidden()) continue;
#if WITH_EDITOR
				if (A->IsHiddenEd()) continue;
#endif
				TArray<UPrimitiveComponent*> WorldPrims;
				A->GetComponents<UPrimitiveComponent>(WorldPrims);
				for (UPrimitiveComponent* WP : WorldPrims)
				{
					if (!LumenHazardsDetail::IsComponentEligibleForLumenHazardAudit(WP)) continue;
					AccumulateSceneBounds(WP);
					if (!bHasNonBackfaceCulledRtMaterial)
					{
						const int32 WpNumMats = WP->GetNumMaterials();
						for (int32 SlotIdx = 0; SlotIdx < WpNumMats; ++SlotIdx)
						{
							if (LumenHazardsDetail::IsShadingModelNonBackfaceCulledInRtShadows(WP->GetMaterial(SlotIdx)))
							{
								bHasNonBackfaceCulledRtMaterial = true;
								break;
							}
						}
					}
				}
			}
		}

		// 3. Classic RT Shadows capsule leak (UE-262054 sibling) + 11. UE-351204 Distant Local Light VSM cache thrash
		for (ULightComponent* Light : Lights)
		{
			const ULocalLightComponent* LocalLight = Cast<ULocalLightComponent>(Light);
			if (!LocalLight || !LocalLight->CastShadows) continue;

			// Match UE 5.9 LightRendering.cpp GetLightOcclusionType & ShouldRenderRayTracingShadowsForLight:
			// - MegaLights only activates when MegaLights is enabled for the project/PPV AND allowed & supported.
			// - MegaLights lights with MegaLightsShadowMethod == VirtualShadowMap still use VSM (ELightOcclusionType::MegaLightsVSM).
			// - Per-light ECastRayTracedShadow::Enabled forces classic RT shadows even when r.RayTracing.Shadows == 0;
			//   UseProjectSetting uses classic RT shadows when r.RayTracing.Shadows > 0 (taking precedence OVER VSM!).
			const bool bLightUsesMegaLights = bMegaLightsActive && LocalLight->bAllowMegaLights;
			const bool bLightUsesMegaLightsVsm = bLightUsesMegaLights &&
				(LocalLight->MegaLightsShadowMethod == EMegaLightsShadowMethod::VirtualShadowMap ||
				 (LocalLight->MegaLightsShadowMethod == EMegaLightsShadowMethod::Default && MegaLightsDefaultShadowMethod == 1));
			bool bRtShadowsEnabledForLightType = true;
			switch (LocalLight->GetLightType())
			{
			case LightType_Point: bRtShadowsEnabledForLightType = bRtShadowsPoint; break;
			case LightType_Spot:  bRtShadowsEnabledForLightType = bRtShadowsSpot; break;
			case LightType_Rect:  bRtShadowsEnabledForLightType = bRtShadowsRect; break;
			default: break;
			}
			const ECastRayTracedShadow::Type RtMode = LocalLight->GetCastRaytracedShadow();
			const bool bUsesClassicRtShadows = bRtShadowsSupported && bRtShadowsEnabledForLightType && !bLightUsesMegaLights &&
				(RtMode == ECastRayTracedShadow::Enabled ||
				 (RtMode == ECastRayTracedShadow::UseProjectSetting && Report.bRayTracedShadowsEnabled));

			if (const UPointLightComponent* PointOrSpot = Cast<UPointLightComponent>(LocalLight))
			{
				if (bUsesClassicRtShadows && PointOrSpot->SourceLength > 0.0f && (bHasNonBackfaceCulledRtMaterial || AvoidSelfIntersectDist > 0.0f))
				{
					++Report.RtShadowCapsuleLeakLightCount;
					const FString LightOwner = PointOrSpot->GetOwner() ? PointOrSpot->GetOwner()->GetName() : TEXT("Light");
					Report.RtShadowCapsuleLeakLightNames.AddUnique(FString::Printf(
						TEXT("%s.%s (SourceLength=%.1fcm)"), *LightOwner, *PointOrSpot->GetName(), PointOrSpot->SourceLength));
				}
			}

			// UE-351204: VSM distant local light mode unconditionally invalidates clean lights every frame when
			// camera/scene reach crosses mip-7 distant threshold ((Dist - R) / R >= 4.0) or DistantLightMode == 2 (Force All).
			// Note: MaxDistantUpdatePerFrame < 0 means unlimited in UE 5.9 ShadowSceneRenderer.cpp:220; MipModeLocal == 1 (Even) never hits mip 7.
			const bool bLightUsesVsm = bVsmEnabled && bVsmCacheEnabled && !bUsesClassicRtShadows &&
				(!bLightUsesMegaLights || bLightUsesMegaLightsVsm) &&
				LocalLight->CastDynamicShadows && LocalLight->Mobility != EComponentMobility::Static;
			if (bLightUsesVsm && (VsmDistantLightMode == 1 || VsmDistantLightMode == 2) && VsmMaxDistantUpdatePerFrame != 0 && LocalLight->AttenuationRadius > 0.0f)
			{
				const FVector LightPos = LocalLight->GetComponentLocation();
				// Derive max scene reach from actual geometry bounds instead of a hardwired radius cutoff.
				double MaxReachCm = 0.0;
				if (ScenePrimBounds.IsValid)
				{
					const FVector FarthestCorner(
						FMath::Max(FMath::Abs(ScenePrimBounds.Min.X - LightPos.X), FMath::Abs(ScenePrimBounds.Max.X - LightPos.X)),
						FMath::Max(FMath::Abs(ScenePrimBounds.Min.Y - LightPos.Y), FMath::Abs(ScenePrimBounds.Max.Y - LightPos.Y)),
						FMath::Max(FMath::Abs(ScenePrimBounds.Min.Z - LightPos.Z), FMath::Abs(ScenePrimBounds.Max.Z - LightPos.Z)));
					MaxReachCm = FarthestCorner.Size();
				}
				// Matches UE ShadowSceneRenderer.cpp GetConservativeMipLevelLocal mip-7 threshold (~5x attenuation radius).
				const bool bEntersDistantMode = (VsmDistantLightMode == 2) ||
					(VsmMipModeLocal != 1 && MaxReachCm >= 5.0 * double(LocalLight->AttenuationRadius));
				if (bEntersDistantMode)
				{
					++Report.VsmDistantPointLightThrashCount;
					const FString LightOwner = LocalLight->GetOwner() ? LocalLight->GetOwner()->GetName() : TEXT("Light");
					Report.VsmDistantPointLightThrashNames.AddUnique(FString::Printf(
						TEXT("%s.%s (AttenuationRadius=%.0fcm, SceneReach=%.0fcm)"),
						*LightOwner, *LocalLight->GetName(), LocalLight->AttenuationRadius, MaxReachCm));
				}
			}
		}

		// 12. UE-261854: Non-Lumen Movable SkyLight DFAO history double-scaled velocity UV offset when ScreenPercentage < 100% / DynRes
		// Gate on !bEffectiveLumenGi (not DynamicGiMethod != 1) so r.Lumen.DiffuseIndirect.Allow == 0 scalability fallback is caught.
		if (!bEffectiveLumenGi && bMeshDistanceFields && bDistanceFieldAo && bAoUseHistory && AoQuality > 0 &&
			((EffectiveScreenPercentage > 0.0f && EffectiveScreenPercentage < 99.5f) || bDynamicResEnabled))
		{
			for (const USkyLightComponent* SL : SkyLights)
			{
				if (SL && SL->Mobility == EComponentMobility::Movable && SL->CastShadows)
				{
					Report.bDfaoHistoryVelocityOffsetRisk = true;
					break;
				}
			}
		}

		// 13. UE-347709 / UE-347065: r.HZBOcclusion != 0 causes per-frame FlushRHIThread stalls (and stereo right-eye false culling under Instanced Stereo)
		// Scope to world-wide audits so single-actor/component audits are not polluted by global occlusion CVars.
		if (bAuditAllWorldPpvs && bAllowOcclusionQueries && HzbOcclusionMode != 0)
		{
			Report.bHzbOcclusionFlushOrStereoRisk = true;
		}

		// 4. UE-347428 opt-in reminder: Masked Landscape with HWRT Lumen when r.RayTracing.Geometry.Landscape.VertexMask == 0
		if (Report.bLumenHardwareRayTracingActive && !bLandscapeVertexMask)
		{
			TSet<const AActor*> FlaggedLandscapeActors;
			auto CheckLandscapeComponentOverride = [](const UPrimitiveComponent* LandComp) -> bool
			{
				if (!LandComp || !LandComp->GetClass()) return false;
				if (FObjectPropertyBase* OverHoleProp = FindFProperty<FObjectPropertyBase>(LandComp->GetClass(), TEXT("OverrideHoleMaterial")))
				{
					if (OverHoleProp->GetObjectPropertyValue_InContainer(LandComp) != nullptr)
					{
						return true;
					}
				}
				if (FObjectPropertyBase* OverMatProp = FindFProperty<FObjectPropertyBase>(LandComp->GetClass(), TEXT("OverrideMaterial")))
				{
					if (UMaterialInterface* OverMat = Cast<UMaterialInterface>(OverMatProp->GetObjectPropertyValue_InContainer(LandComp)))
					{
						if (OverMat->GetBlendMode() == BLEND_Masked)
						{
							return true;
						}
					}
				}
				return false;
			};

			// Check direct/per-component ULandscapeComponent overrides first (supports direct SingleComp audits too)
			for (UPrimitiveComponent* LandComp : LandscapeComponents)
			{
				if (!CheckLandscapeComponentOverride(LandComp)) continue;
				const AActor* OwnerLand = LandComp->GetOwner();
				if (SingleComp != nullptr)
				{
					++Report.MaskedLandscapeBlockingLumenCount;
					Report.MaskedLandscapeNames.AddUnique(OwnerLand
						? FString::Printf(TEXT("%s.%s"), *OwnerLand->GetName(), *LandComp->GetName())
						: LandComp->GetName());
					if (OwnerLand) FlaggedLandscapeActors.Add(OwnerLand);
				}
				else if (!OwnerLand || !FlaggedLandscapeActors.Contains(OwnerLand))
				{
					if (OwnerLand) FlaggedLandscapeActors.Add(OwnerLand);
					++Report.MaskedLandscapeBlockingLumenCount;
					Report.MaskedLandscapeNames.AddUnique(OwnerLand ? OwnerLand->GetName() : LandComp->GetName());
				}
			}

			for (AActor* Land : LandscapeActors)
			{
				if (!Land || FlaggedLandscapeActors.Contains(Land)) continue;
				bool bHasMaskOrHoleMat = false;
				if (FObjectPropertyBase* HoleProp = FindFProperty<FObjectPropertyBase>(Land->GetClass(), TEXT("LandscapeHoleMaterial")))
				{
					if (HoleProp->GetObjectPropertyValue_InContainer(Land) != nullptr)
					{
						bHasMaskOrHoleMat = true;
					}
				}
				if (!bHasMaskOrHoleMat)
				{
					if (FObjectPropertyBase* MatProp = FindFProperty<FObjectPropertyBase>(Land->GetClass(), TEXT("LandscapeMaterial")))
					{
						if (UMaterialInterface* LandMat = Cast<UMaterialInterface>(MatProp->GetObjectPropertyValue_InContainer(Land)))
						{
							if (LandMat->GetBlendMode() == BLEND_Masked)
							{
								bHasMaskOrHoleMat = true;
							}
						}
					}
				}
				if (bHasMaskOrHoleMat)
				{
					FlaggedLandscapeActors.Add(Land);
					++Report.MaskedLandscapeBlockingLumenCount;
					Report.MaskedLandscapeNames.AddUnique(Land->GetName());
				}
			}
		}

		// 5b. UE 5.9 Groom SampleCount==0 + GlobalInterpolation D3D12 RDG crash hazard (RenderGraphValidation.cpp:519 via GroomManager.cpp:1030)
		//     Audited across ALL GroomCrashCandidates (including hidden or pre-registration components) without inflating InspectedPrimitiveCount!
		for (UPrimitiveComponent* P : GroomCrashCandidates)
		{
			if (!IsValid(P)) continue;
			const FString OwnerName = P->GetOwner() ? P->GetOwner()->GetName() : TEXT("Component");
			const FString CompLabel = FString::Printf(TEXT("%s.%s"), *OwnerName, *P->GetName());
			UObject* GroomAssetObj = nullptr;
			UObject* BindingAssetObj = nullptr;
			if (const FObjectPropertyBase* GAP = FindFProperty<FObjectPropertyBase>(P->GetClass(), TEXT("GroomAsset")))
			{
				GroomAssetObj = GAP->GetObjectPropertyValue_InContainer(P);
			}
			if (!GroomAssetObj)
			{
				if (const FObjectPropertyBase* GAP2 = FindFProperty<FObjectPropertyBase>(P->GetClass(), TEXT("GroomAssetBeingLoaded")))
				{
					GroomAssetObj = GAP2->GetObjectPropertyValue_InContainer(P);
				}
			}
			if (const FObjectPropertyBase* BAP = FindFProperty<FObjectPropertyBase>(P->GetClass(), TEXT("BindingAsset")))
			{
				BindingAssetObj = BAP->GetObjectPropertyValue_InContainer(P);
			}
			if (!BindingAssetObj)
			{
				if (const FObjectPropertyBase* BAP2 = FindFProperty<FObjectPropertyBase>(P->GetClass(), TEXT("BindingAssetBeingLoaded")))
				{
					BindingAssetObj = BAP2->GetObjectPropertyValue_InContainer(P);
				}
			}
			if (!IsValid(GroomAssetObj) || !IsValid(BindingAssetObj)) continue;

			bool bEvaluatedViaGroomHook = false;
			bool bHasZeroRbfHazard = false;
			FGroomBackendHooks GroomHooks;
			if (TryGetGroomBackend(GroomHooks) && GroomHooks.HasZeroRbfGlobalInterpCrashHazard != nullptr)
			{
				bEvaluatedViaGroomHook = true;
				bHasZeroRbfHazard = GroomHooks.HasZeroRbfGlobalInterpCrashHazard(P, nullptr);
			}

			int32 NumInterpPts = 100;
			bool bGotInterpPts = false;
			if (UFunction* GetPtsFn = BindingAssetObj->GetClass()->FindFunctionByName(TEXT("GetNumInterpolationPoints")))
			{
				if (const FIntProperty* RetP = CastField<FIntProperty>(GetPtsFn->GetReturnProperty()); RetP && GetPtsFn->ParmsSize > 0)
				{
					TArray<uint8, TInlineAllocator<16>> Parms;
					Parms.SetNumZeroed(GetPtsFn->ParmsSize);
					BindingAssetObj->ProcessEvent(GetPtsFn, Parms.GetData());
					NumInterpPts = RetP->GetPropertyValue_InContainer(Parms.GetData());
					bGotInterpPts = true;
				}
			}
			if (!bGotInterpPts)
			{
				if (const FIntProperty* PtsProp = FindFProperty<FIntProperty>(BindingAssetObj->GetClass(), TEXT("NumInterpolationPoints")))
				{
					NumInterpPts = PtsProp->GetPropertyValue_InContainer(BindingAssetObj);
					bGotInterpPts = true;
				}
			}

			if (!bEvaluatedViaGroomHook)
			{
				bool bIsSkeletalBinding = true;
				if (const FProperty* BindTypeProp = FindFProperty<FProperty>(BindingAssetObj->GetClass(), TEXT("GroomBindingType")))
				{
					if (const FEnumProperty* EP = CastField<FEnumProperty>(BindTypeProp))
					{
						if (const FNumericProperty* UnderP = EP->GetUnderlyingProperty())
						{
							bIsSkeletalBinding = (UnderP->GetSignedIntPropertyValue(EP->ContainerPtrToValuePtr<void>(BindingAssetObj)) == 0);
						}
					}
					else if (const FNumericProperty* NP = CastField<FNumericProperty>(BindTypeProp))
					{
						bIsSkeletalBinding = (NP->GetSignedIntPropertyValue(NP->ContainerPtrToValuePtr<void>(BindingAssetObj)) == 0);
					}
				}

				if (bGotInterpPts && NumInterpPts <= 0 && bIsSkeletalBinding)
				{
					bool bAssetGlobalInterp = false;
					if (const FBoolProperty* EnGlobalP = FindFProperty<FBoolProperty>(GroomAssetObj->GetClass(), TEXT("EnableGlobalInterpolation")))
					{
						bAssetGlobalInterp = EnGlobalP->GetPropertyValue_InContainer(GroomAssetObj);
					}
					int32 MaxKnownGroups = 0;
					for (const TCHAR* ArrName : { TEXT("HairGroupsInfo"), TEXT("HairGroupsInterpolation"), TEXT("HairGroupsLOD") })
					{
						if (const FArrayProperty* ArrP = FindFProperty<FArrayProperty>(GroomAssetObj->GetClass(), ArrName))
						{
							FScriptArrayHelper ArrH(ArrP, ArrP->ContainerPtrToValuePtr<void>(GroomAssetObj));
							MaxKnownGroups = FMath::Max(MaxKnownGroups, ArrH.Num());
						}
					}
					bool bAnyLodGlobalInterp = false;
					if (const FArrayProperty* LodGroupsProp = FindFProperty<FArrayProperty>(GroomAssetObj->GetClass(), TEXT("HairGroupsLOD")))
					{
						const FStructProperty* GroupStructP = CastField<FStructProperty>(LodGroupsProp->Inner);
						FScriptArrayHelper GroupsHelper(LodGroupsProp, LodGroupsProp->ContainerPtrToValuePtr<void>(GroomAssetObj));
						if (GroupsHelper.Num() == 0 || MaxKnownGroups > GroupsHelper.Num())
						{
							bAnyLodGlobalInterp = bAssetGlobalInterp;
						}
						for (int32 g = 0; !bAnyLodGlobalInterp && GroupStructP && g < GroupsHelper.Num(); ++g)
						{
							const uint8* GroupPtr = GroupsHelper.GetRawPtr(g);
							const FArrayProperty* LodsArrP = FindFProperty<FArrayProperty>(GroupStructP->Struct, TEXT("LODs"));
							const FStructProperty* LodSetStructP = LodsArrP ? CastField<FStructProperty>(LodsArrP->Inner) : nullptr;
							if (!LodsArrP || !LodSetStructP)
							{
								bAnyLodGlobalInterp = bAnyLodGlobalInterp || bAssetGlobalInterp;
								continue;
							}
							FScriptArrayHelper LodsHelper(LodsArrP, LodsArrP->ContainerPtrToValuePtr<void>(GroupPtr));
							if (LodsHelper.Num() == 0)
							{
								bAnyLodGlobalInterp = bAnyLodGlobalInterp || bAssetGlobalInterp;
							}
							const FProperty* BindOverrideP = FindFProperty<FProperty>(LodSetStructP->Struct, TEXT("BindingType"));
							const FProperty* GlobalInterpOverrideP = FindFProperty<FProperty>(LodSetStructP->Struct, TEXT("GlobalInterpolation"));
							auto ReadEnumInt = [](const FProperty* Prop, const void* Container, int64 DefaultVal) -> int64
							{
								if (!Prop || !Container) return DefaultVal;
								if (const FEnumProperty* EP = CastField<FEnumProperty>(Prop))
								{
									if (const FNumericProperty* UP = EP->GetUnderlyingProperty())
									{
										return UP->GetSignedIntPropertyValue(EP->ContainerPtrToValuePtr<void>(Container));
									}
								}
								if (const FNumericProperty* NP = CastField<FNumericProperty>(Prop))
								{
									return NP->GetSignedIntPropertyValue(NP->ContainerPtrToValuePtr<void>(Container));
								}
								return DefaultVal;
							};
							for (int32 l = 0; l < LodsHelper.Num(); ++l)
							{
								const uint8* LodPtr = LodsHelper.GetRawPtr(l);
								const int64 BindTypeVal = ReadEnumInt(BindOverrideP, LodPtr, 2);
								if (BindTypeVal != 2) continue;
								const int64 GlobalOvr = ReadEnumInt(GlobalInterpOverrideP, LodPtr, 0);
								const bool bLodGlobal = (GlobalOvr == 1) || (GlobalOvr == 0 && bAssetGlobalInterp);
								if (bLodGlobal)
								{
									bAnyLodGlobalInterp = true;
									break;
								}
							}
						}
					}
					else
					{
						bAnyLodGlobalInterp = bAssetGlobalInterp;
					}
					bHasZeroRbfHazard = bAnyLodGlobalInterp;
				}
			}

			if (bHasZeroRbfHazard)
			{
				++Report.GroomZeroRbfGlobalInterpCrashComponentCount;
				Report.GroomZeroRbfGlobalInterpCrashNames.AddUnique(FString::Printf(
					TEXT("%s (Groom=%s, Binding=%s, NumInterpolationPoints=%d)"),
					*CompLabel, *GroomAssetObj->GetName(), *BindingAssetObj->GetName(), NumInterpPts));
			}
		}

		if (Report.CardSharingCpdCollisionCount > 0)
		{
			Report.FailureCodes.AddUnique(TEXT("LUMEN_CARD_SHARING_CPD_COLLISION"));
			Report.RecommendedActions.Add(TEXT("UE-313528: Run auto_fix_lumen_card_sharing_for_custom_primitive_data() (zero-shader-cost per-material workaround) or set r.LumenScene.SurfaceCache.DetectCardSharingCompatibility 0."));
		}
		if (Report.bHwrtMaskedRefractionPhantomRayRisk)
		{
			Report.FailureCodes.AddUnique(TEXT("LUMEN_HWRT_MASKED_REFRACTION_PHANTOM_RAY_RISK"));
			Report.RecommendedActions.Add(TEXT("UE 5.9 HWRT HitLighting + MaxRefractionBounces > 0 fires phantom camera-origin (0,0,0) rays & 2x sky inside BLEND_Masked cutouts (LumenHardwareRayTracingCommon.ush:1121). Set MaxRefractionBounces=0 in stock UE 5.9 or apply upstream shader fix."));
		}
		if (Report.RtShadowCapsuleLeakLightCount > 0)
		{
			Report.FailureCodes.AddUnique(TEXT("RT_SHADOWS_CAPSULE_SOURCE_LENGTH_LEAK_RISK"));
			Report.RecommendedActions.Add(TEXT("Classic RT Shadows with SourceLength > 0 leak noisy light into shadows on SSS/TwoSidedFoliage/Eye/Hair and hit uninitialized FMinimalPayload in RayTracingOcclusionRGS.usf. Enable MegaLights or VSM for these lights, or set SourceLength=0 in stock UE 5.9."));
		}
		if (Report.MaskedLandscapeBlockingLumenCount > 0)
		{
			Report.FailureCodes.AddUnique(TEXT("LUMEN_HWRT_MASKED_LANDSCAPE_SHADOW_BLOCK"));
			Report.RecommendedActions.Add(TEXT("UE-347428: Masked Landscape visibility holes block HWRT Lumen Scene direct lighting while r.RayTracing.Geometry.Landscape.VertexMask=0. Enable r.RayTracing.Geometry.Landscape.VertexMask 1 for caves/holes."));
		}
		if (Report.NiagaraHwrtShadowAliasComponentCount > 0)
		{
			Report.FailureCodes.AddUnique(TEXT("LUMEN_DYNAMIC_RT_NIAGARA_MESHCARDS_ALIAS_RISK"));
			Report.RecommendedActions.Add(TEXT("CastShadow Niagara components allocate dynamic GPUScene RT slots that can alias uninitialized/stale entries in Lumen.SceneInstanceIndexToMeshCardsIndexBuffer and bake lingering shadow trails into Surface Cache cards."));
		}
		if (Report.ShadowCastingBackdropCount > 0)
		{
			Report.FailureCodes.AddUnique(TEXT("LOOKDEV_UNLIT_BACKDROP_CASTS_SHADOW"));
			Report.RecommendedActions.Add(TEXT("Turn off Cast Shadow on the unlit planes and backdrops listed in Backdrops with bCastsShadow."));
		}
		if (Report.DistanceFieldBackdropCount > 0)
		{
			Report.FailureCodes.AddUnique(TEXT("LOOKDEV_UNLIT_BACKDROP_IN_DISTANCE_FIELD"));
			Report.RecommendedActions.Add(TEXT("Turn off Affect Distance Field Lighting on the unlit planes and backdrops listed in Backdrops with bInDistanceFieldLighting. It is a separate setting from Cast Shadow."));
		}
		if (Report.VsmNaniteSkinnedRigidComponentCount > 0)
		{
			Report.FailureCodes.AddUnique(TEXT("VSM_NANITE_SKINNED_RIGID_INVALIDATION_RISK"));
			Report.RecommendedActions.Add(TEXT("UE-328823: Stock UE 5.9 Nanite skinned meshes ignore ShadowCacheInvalidationBehavior=Rigid/Static in NaniteClusterCulling.usf & VSMUpdateViewInstanceStateCS, thrashing VSM pages every frame. Apply upstream PR or disable Nanite on static/rigid skeletal meshes."));
		}
		if (Report.VsmNonNaniteGhostShadowComponentCount > 0)
		{
			Report.FailureCodes.AddUnique(TEXT("VSM_NONNANITE_UNREFERENCED_GHOST_SHADOW_RISK"));
			Report.RecommendedActions.Add(TEXT("UE-384626: With r.Shadow.Virtual.NonNanite.IncludeInCoarsePages=0, destroying Non-Nanite shadow casters leaves permanent stale ghost shadows in unreferenced VSM clipmap pages (VirtualShadowMapPhysicalPageManagement.usf strips VSM_FLAG_DETAIL_GEOMETRY). Keep IncludeInCoarsePages=1 in stock UE 5.9 or enable Nanite."));
		}
		if (Report.VsmDistantPointLightThrashCount > 0)
		{
			Report.FailureCodes.AddUnique(TEXT("VSM_DISTANT_POINT_LIGHT_CACHE_THRASH_RISK"));
			Report.RecommendedActions.Add(TEXT("UE-351204: Clean distant VSM local lights (Point/Spot/Rect) continuously evict & re-render their shadow map(s) every frame once camera distance exceeds ~5x AttenuationRadius (ShadowSceneRenderer.cpp round-robin lacks dirty check). Set r.Shadow.Virtual.DistantLightMode=0 or MaxDistantUpdatePerFrame=0 for static distant lights in stock UE 5.9."));
		}
		if (Report.LocalExposurePreExposureHazardVolumeCount > 0)
		{
			Report.FailureCodes.AddUnique(TEXT("LOCAL_EXPOSURE_PREEXPOSURE_SWING_RISK"));
			Report.RecommendedActions.Add(TEXT("UE-327117: Bilateral Local Exposure with low Shadow/Highlight Contrast or paired with AEM_Manual causes 90x-177,000x PreExposure jumps in dark scenes or when toggling ShowFlag.VisualizeHDR. Avoid ShadowContrastScale<=0.25 or Manual+Bilateral mismatch in stock UE 5.9."));
		}
		if (Report.HwrtCubeArrayOpcodeMaterialCount > 0)
		{
			Report.FailureCodes.AddUnique(TEXT("HWRT_TEXTURE_CUBE_ARRAY_SAMPLE_OPCODE_ERROR"));
			Report.RecommendedActions.Add(TEXT("UE-263190: TextureSampleParameterCubeArray with MipValueMode=None fails DXR closesthit compilation ('Opcode Sample not valid in shader model lib_6_6(closesthit)'). Set MipValueMode=MipLevel (ConstMipValue=0) as a stock UE 5.9 workaround."));
		}
		if (Report.WaterBodyStaticShadowComponentCount > 0)
		{
			Report.FailureCodes.AddUnique(TEXT("WATER_BODY_STATIC_SHADOW_BAKE_RISK"));
			Report.RecommendedActions.Add(TEXT("UE-238815: Internal WaterBodyInfoMeshComponent / WaterBodyStaticMeshComponent defaults to CastShadow=true & bCastStaticShadow=true, baking opaque black static shadows onto lakebeds/riverbeds. Disable CastShadow and bCastStaticShadow on those components before baking."));
		}
		if (Report.GroomZeroRbfGlobalInterpCrashComponentCount > 0)
		{
			Report.FailureCodes.AddUnique(TEXT("GROOM_GLOBAL_INTERP_ZERO_RBF_RDG_CRASH_HAZARD"));
			Report.RecommendedActions.Add(TEXT("UE 5.9 Fatal D3D12 RDG Crash Hazard (RenderGraphValidation.cpp:519): UGroomBindingAsset with NumInterpolationPoints==0 leaves DeformedSamplePositionsBuffer null while UGroomAsset GlobalInterpolation is enabled on one or more LODs (including !bVisible). Run auto_fix_meta_human_medium_groom_card_binding() or rebuild binding with NumInterpolationPoints >= 100 / disable GlobalInterpolation across all LODs."));
		}
		if (Report.SkinnedNaniteMaskedMorphCrashCount > 0)
		{
			Report.FailureCodes.AddUnique(TEXT("HWRT_SKINNED_NANITE_MASKED_MORPHTARGET_CRASH_RISK"));
			Report.RecommendedActions.Add(TEXT("UE 5.9 D3D12 RHIThread Crash Risk: Skinned Nanite mesh combining BLEND_Masked material + MorphTargets triggers RHI/SBT hazards. Disable Nanite on morph-driven masked skeletal meshes."));
		}
		if (Report.DynamicMaskedFollowerHwrtSbtCount > 0)
		{
			Report.FailureCodes.AddUnique(TEXT("HWRT_DYNAMIC_MASKED_FOLLOWER_SBT_RISK"));
			Report.RecommendedActions.Add(TEXT("UE 5.9 HWRT Persistent-SBT Risk: Dynamic BLEND_Masked LeaderPose/Cloth/Morph skeletal followers under Hardware Ray Tracing risk stale Shader Binding Table entries; set bCastRayTracedShadows=false / bVisibleInRayTracing=false on dynamic masked garments or use opaque/translucent shading."));
		}
		if (Report.MissingMaterialUsageFlagCount > 0)
		{
			Report.FailureCodes.AddUnique(TEXT("MATERIAL_MISSING_REQUIRED_USAGE_FLAG"));
			Report.RecommendedActions.Add(TEXT("One or more assigned materials lack required usage flags (MATUSAGE_SkeletalMesh / Clothing / MorphTargets / HairStrands / Nanite) and will render WorldGridMaterial fallback in packaged/cooked/NullRHI builds."));
		}
		if (Report.ConformalFollowerVsmSelfShadowCount > 0)
		{
			Report.FailureCodes.AddUnique(TEXT("VSM_CONFORMAL_FOLLOWER_SELF_SHADOW_DIAMOND_RISK"));
			Report.RecommendedActions.Add(TEXT("Conformal LeaderPose garment/follower casting Virtual Shadow Maps over a shadow-casting body causes grazing VSM self-shadow diamond artifacts; disable CastShadow (or use bCastContactShadow=false / leader-only shadow) on tight conformal layers."));
		}
		if (Report.FloatingDebugTextOrWidgetShadowCount > 0)
		{
			Report.FailureCodes.AddUnique(TEXT("FLOATING_DEBUG_TEXT_OR_WIDGET_CASTS_SHADOW"));
			Report.RecommendedActions.Add(TEXT("Visible TextRenderComponent or WidgetComponent has CastShadow=true, projecting floating debug text/UI shadows onto scene geometry; set CastShadow=false."));
		}
		if (Report.bDfaoHistoryVelocityOffsetRisk)
		{
			Report.FailureCodes.AddUnique(TEXT("DFAO_HISTORY_VELOCITY_UV_OFFSET_RISK"));
			Report.RecommendedActions.Add(TEXT("UE-261854: Non-Lumen Movable SkyLight DFAO double-scales velocity UV when ScreenPercentage < 100% or DynamicRes is active (DistanceFieldLightingPost.usf:197), causing right-shifted AO invalidation on moving objects. Keep ScreenPercentage=100 or use Lumen in stock UE 5.9."));
		}
		if (Report.bHzbOcclusionFlushOrStereoRisk)
		{
			Report.FailureCodes.AddUnique(TEXT("HZB_OCCLUSION_FLUSH_OR_STEREO_RISK"));
			Report.RecommendedActions.Add(bInstancedStereo
				? TEXT("UE-347709 / UE-347065: r.HZBOcclusion != 0 triggers per-frame FlushRHIThread stalls in FHZBOcclusionTester::MapResults AND falsely culls right-eye objects under vr.InstancedStereo=1 (left-eye-only HZB test). Keep r.HZBOcclusion=0 in stock UE 5.9.")
				: TEXT("UE-347709: r.HZBOcclusion != 0 triggers synchronous FlushRHIThread stalls in FHZBOcclusionTester::MapResults (single unbuffered readback without IsReady check). Keep r.HZBOcclusion=0 in stock UE 5.9."));
		}

		Report.FailureCode = Report.FailureCodes.Num() > 0 ? Report.FailureCodes[0] : FString();
		Report.bPassed = Report.FailureCodes.IsEmpty();
		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — LumenLightingHazards] %s (%s) | Prims=%d Mats=%d Lights=%d | CpdCardShare=%d HwrtMaskedRefract=%d RtCapsuleLeak=%d MaskedLand=%d NiagaraHwrt=%d GroomZeroRbf=%d Backdrops=%d VsmNaniteRigid=%d VsmNonNaniteGhost=%d VsmDistantPL=%d LocalExp=%d CubeArrRT=%d WaterShadow=%d DfaoOff=%d HzbRisk=%d"),
			*Report.TargetName, Report.bPassed ? TEXT("PASS") : *Report.FailureCode,
			Report.InspectedPrimitiveCount, Report.InspectedMaterialCount, Report.InspectedLightCount,
			Report.CardSharingCpdCollisionCount, Report.MaskedRefractionHazardMaterialCount,
			Report.RtShadowCapsuleLeakLightCount, Report.MaskedLandscapeBlockingLumenCount,
			Report.NiagaraHwrtShadowAliasComponentCount, Report.GroomZeroRbfGlobalInterpCrashComponentCount,
			Report.Backdrops.Num(),
			Report.VsmNaniteSkinnedRigidComponentCount, Report.VsmNonNaniteGhostShadowComponentCount,
			Report.VsmDistantPointLightThrashCount, Report.LocalExposurePreExposureHazardVolumeCount,
			Report.HwrtCubeArrayOpcodeMaterialCount, Report.WaterBodyStaticShadowComponentCount,
			Report.bDfaoHistoryVelocityOffsetRisk ? 1 : 0, Report.bHzbOcclusionFlushOrStereoRisk ? 1 : 0);
		if (Report.Backdrops.Num() > 0)
		{
			Report.SummaryLog += TEXT(" | Backdrops: ") + LumenLookdevDetail::DescribeBackdrops(Report.Backdrops);
		}

		return Report;
	}

	FLumenCardSharingAutoFixReport AutoFixLumenCardSharingForCustomPrimitiveData(
		UObject* TargetWorldOrActorOrMaterial,
		bool bUseGlobalCVarFallback,
		bool bSaveModifiedAssets)
	{
		FLumenCardSharingAutoFixReport Report;

		if (TargetWorldOrActorOrMaterial != nullptr &&
			Cast<UWorld>(TargetWorldOrActorOrMaterial) == nullptr &&
			Cast<AActor>(TargetWorldOrActorOrMaterial) == nullptr &&
			Cast<UPrimitiveComponent>(TargetWorldOrActorOrMaterial) == nullptr &&
			Cast<UMaterialInterface>(TargetWorldOrActorOrMaterial) == nullptr)
		{
			Report.bSuccess = false;
			Report.SummaryLog = FString::Printf(
				TEXT("[AgentDataOptics — AutoFixLumenCardSharingCPD] Failed: unsupported target object '%s' (expected UWorld, AActor, UPrimitiveComponent, or UMaterialInterface)."),
				*TargetWorldOrActorOrMaterial->GetName());
			return Report;
		}

		const FLumenLightingHazardsReport BeforeAudit = AuditLumenAndRayTracingSceneHazards(TargetWorldOrActorOrMaterial);
		Report.BeforeCollisionCount = BeforeAudit.CardSharingCpdCollisionCount;

		if (BeforeAudit.FailureCode == TEXT("LUMEN_HAZARDS_INVALID_TARGET"))
		{
			Report.SummaryLog = TEXT("[AgentDataOptics — AutoFixLumenCardSharingCPD] Failed: could not resolve target world/actor/material.");
			return Report;
		}
		if (BeforeAudit.CardSharingCpdCollisionCount == 0)
		{
			Report.bSuccess = true;
			Report.AfterCollisionCount = 0;
			Report.SummaryLog = TEXT("[AgentDataOptics — AutoFixLumenCardSharingCPD] No UE-313528 Nanite Custom Primitive Data card-sharing collisions detected; nothing to fix.");
			return Report;
		}

		if (bUseGlobalCVarFallback)
		{
			if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(TEXT("r.LumenScene.SurfaceCache.DetectCardSharingCompatibility")))
			{
				Var->Set(0, ECVF_SetByConsole);
				Report.bAppliedGlobalCVarFallback = true;
			}
			FlushRenderingCommands();
			const FLumenLightingHazardsReport AfterAudit = AuditLumenAndRayTracingSceneHazards(TargetWorldOrActorOrMaterial);
			Report.AfterCollisionCount = AfterAudit.CardSharingCpdCollisionCount;
			Report.bSuccess = (Report.AfterCollisionCount == 0);
			Report.SummaryLog = FString::Printf(
				TEXT("[AgentDataOptics — AutoFixLumenCardSharingCPD] Applied global CVar fallback (r.LumenScene.SurfaceCache.DetectCardSharingCompatibility=0): Before=%d After=%d"),
				Report.BeforeCollisionCount, Report.AfterCollisionCount);
			return Report;
		}

		// Collect offending base UMaterial* assets and affected UPrimitiveComponent*s
		TSet<UMaterial*> OffendingBaseMaterials;
		TArray<UPrimitiveComponent*> AffectedComps;

		auto CollectMaterial = [&](UMaterialInterface* Mat, UPrimitiveComponent* Comp)
		{
			if (!Mat) return;
			if (!LumenHazardsDetail::IsMaterialAffectedByCardSharingCpdBug(Mat)) return;
			if (UMaterial* BaseMat = Mat->GetMaterial())
			{
				OffendingBaseMaterials.Add(BaseMat);
				if (Comp)
				{
					AffectedComps.AddUnique(Comp);
				}
			}
		};

		auto CollectFromEligiblePrim = [&](UPrimitiveComponent* P)
		{
			if (!LumenHazardsDetail::IsComponentEligibleForLumenHazardAudit(P)) return;
			if (!LumenHazardsDetail::IsPrimitiveNaniteEnabled(P)) return;
			if (!LumenHazardsDetail::DoesLiveProxyConfirmCardSharingCollision(P)) return;
			for (int32 i = 0; i < P->GetNumMaterials(); ++i)
			{
				CollectMaterial(P->GetMaterial(i), P);
			}
		};

		if (UMaterialInterface* DirectMat = Cast<UMaterialInterface>(TargetWorldOrActorOrMaterial))
		{
			CollectMaterial(DirectMat, nullptr);
		}
		else if (UPrimitiveComponent* SingleComp = Cast<UPrimitiveComponent>(TargetWorldOrActorOrMaterial))
		{
			CollectFromEligiblePrim(SingleComp);
		}
		else if (AActor* SingleActor = Cast<AActor>(TargetWorldOrActorOrMaterial))
		{
			TArray<UPrimitiveComponent*> Comps;
			SingleActor->GetComponents<UPrimitiveComponent>(Comps);
			for (UPrimitiveComponent* P : Comps)
			{
				CollectFromEligiblePrim(P);
			}
		}
		else if (TargetWorldOrActorOrMaterial == nullptr || Cast<UWorld>(TargetWorldOrActorOrMaterial) != nullptr)
		{
			if (UWorld* World = LumenHazardsDetail::ResolveTargetWorld(TargetWorldOrActorOrMaterial))
			{
				for (TActorIterator<AActor> It(World); It; ++It)
				{
					AActor* Actor = *It;
					if (!Actor || Actor->IsHidden()) continue;
#if WITH_EDITOR
					if (Actor->IsHiddenEd()) continue;
#endif
					TArray<UPrimitiveComponent*> Comps;
					Actor->GetComponents<UPrimitiveComponent>(Comps);
					for (UPrimitiveComponent* P : Comps)
					{
						CollectFromEligiblePrim(P);
					}
				}
			}
		}
		else
		{
			Report.bSuccess = false;
			Report.SummaryLog = FString::Printf(
				TEXT("[AgentDataOptics — LumenCardSharingAutoFix] Failed: unsupported target object '%s' (expected UWorld, AActor, UPrimitiveComponent, or UMaterialInterface)."),
				*TargetWorldOrActorOrMaterial->GetName());
			return Report;
		}

		int32 FailedSaveMaterialCount = 0;
#if WITH_EDITOR
		for (UMaterial* BaseMat : OffendingBaseMaterials)
		{
			if (!BaseMat) continue;
			if (!BaseMat->GetEditorOnlyData() || !LumenHazardsDetail::CanModifyMaterialAsset(BaseMat))
			{
				++Report.SkippedReadOnlyEngineMaterialCount;
				Report.SkippedMaterialNames.AddUnique(BaseMat->GetPathName());
				continue;
			}

			bool bAlreadyHasWorkaroundNode = false;
			for (const UMaterialExpression* Expr : BaseMat->GetExpressions())
			{
				if (Expr && Expr->Desc == LumenHazardsDetail::CpdWorkaroundNodeDesc)
				{
					bAlreadyHasWorkaroundNode = true;
					break;
				}
			}

			if (!bAlreadyHasWorkaroundNode)
			{
				BaseMat->Modify();
				BaseMat->PreEditChange(nullptr);
				UMaterialExpressionActorPositionWS* Node = NewObject<UMaterialExpressionActorPositionWS>(BaseMat);
				Node->Desc = LumenHazardsDetail::CpdWorkaroundNodeDesc;
				Node->MaterialExpressionEditorX = -600;
				Node->MaterialExpressionEditorY = -400;
				BaseMat->GetExpressionCollection().AddExpression(Node);
				BaseMat->UpdateCachedExpressionData();
				BaseMat->PostEditChange();
				BaseMat->MarkPackageDirty();
			}
			else
			{
				BaseMat->Modify();
				BaseMat->UpdateCachedExpressionData();
				BaseMat->PostEditChange();
				BaseMat->MarkPackageDirty();
			}

			if (bSaveModifiedAssets)
			{
				const UPackage* Pkg = BaseMat->GetOutermost();
				const bool bIsTransientPkg = !Pkg || Pkg->GetName().StartsWith(TEXT("/Engine/Transient"));
				if (!bIsTransientPkg && !LumenHazardsDetail::SaveUserMaterialPackage(BaseMat))
				{
					++FailedSaveMaterialCount;
				}
			}

			++Report.FixedMaterialCount;
			Report.FixedMaterialNames.AddUnique(BaseMat->GetPathName());
		}
#endif

		TSet<UWorld*> DirtyWorlds;
		for (UPrimitiveComponent* P : AffectedComps)
		{
			if (P && P->IsRegistered())
			{
				P->MarkRenderStateDirty();
				if (UWorld* CompWorld = P->GetWorld())
				{
					DirtyWorlds.Add(CompWorld);
				}
			}
		}
		for (UWorld* DirtyWorld : DirtyWorlds)
		{
			DirtyWorld->SendAllEndOfFrameUpdates();
		}
		FlushRenderingCommands();

		const FLumenLightingHazardsReport AfterAudit = AuditLumenAndRayTracingSceneHazards(TargetWorldOrActorOrMaterial);
		Report.AfterCollisionCount = AfterAudit.CardSharingCpdCollisionCount;
		Report.bSuccess = (Report.AfterCollisionCount == 0 && FailedSaveMaterialCount == 0);
		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — AutoFixLumenCardSharingCPD] %s | Before=%d After=%d FixedMats=%d SkippedEngineMats=%d FailedSaves=%d"),
			Report.bSuccess ? TEXT("SUCCESS") : TEXT("PARTIAL"),
			Report.BeforeCollisionCount, Report.AfterCollisionCount,
			Report.FixedMaterialCount, Report.SkippedReadOnlyEngineMaterialCount, FailedSaveMaterialCount);
		return Report;
	}
}

#endif // ADO_WITH_LUMEN_LOOKDEV

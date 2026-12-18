// Copyright Solarian Industries LLC. MIT License.

#include "ADO/ADO_Destructible.h"

#if ADO_WITH_GEOMETRY_COLLECTION

#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GeometryCollection/GeometryCollectionComponent.h"
#include "GeometryCollection/GeometryCollectionObject.h"
#include "Materials/Material.h"
#include "Materials/MaterialInterface.h"
#include "Misc/Paths.h"
#include "PreviewScene.h"
#include "UObject/GCObjectScopeGuard.h"

namespace ADO_NS
{
	FDestructibleValidationReport InspectDestructibleDataOptics(
		UObject* TargetGeometryCollectionOrComponent,
		int32 Resolution,
		const FString& OptionalDiagnosticStripPngPath)
	{
		FDestructibleValidationReport Report;
		if (!TargetGeometryCollectionOrComponent)
		{
			Report.SummaryLog = TEXT("[AgentDataOptics — Destructible] Failed: Target is null.");
			return Report;
		}

		FGCObjectScopeGuard TargetGuard(TargetGeometryCollectionOrComponent);
		const int32 SafeRes = FMath::Clamp(Resolution, 128, 1024);

		TUniquePtr<FPreviewScene> TransientScene;
		UGeometryCollectionComponent* GCComp = Cast<UGeometryCollectionComponent>(TargetGeometryCollectionOrComponent);
		UWorld* EvalWorld = GCComp ? GCComp->GetWorld() : nullptr;

		if (!GCComp)
		{
			UGeometryCollection* GCAsset = Cast<UGeometryCollection>(TargetGeometryCollectionOrComponent);
			if (!GCAsset)
			{
				Report.SummaryLog = TEXT("[AgentDataOptics — Destructible] Failed: Target must be UGeometryCollection or UGeometryCollectionComponent.");
				return Report;
			}
			FPreviewScene::ConstructionValues CV;
			CV.SetTransactional(false);
			CV.SetCreatePhysicsScene(false);
			TransientScene = MakeUnique<FPreviewScene>(CV);
			EvalWorld = TransientScene->GetWorld();
			AActor* Host = EvalWorld->SpawnActor<AActor>();
			GCComp = NewObject<UGeometryCollectionComponent>(Host);
			GCComp->SetRestCollection(GCAsset);
			Host->SetRootComponent(GCComp);
			GCComp->RegisterComponent();
		}

		Report.bFallbackMaterialDetected = CheckComponentHasFallbackOrInvalidMaterial(GCComp);
		const UMaterial* DefaultSurf = UMaterial::GetDefaultMaterial(MD_Surface);
		for (int32 m = 1; m < GCComp->GetNumMaterials(); ++m)
		{
			UMaterialInterface* Mat = GCComp->GetMaterial(m);
			if (!Mat || !Mat->GetMaterial() || Mat->GetMaterial() == DefaultSurf || Mat->GetMaterial()->GetName().Contains(TEXT("WorldGridMaterial")))
			{
				Report.bInternalFractureFaceFallbackDetected = true;
			}
		}

		FCaptureSession Session(EvalWorld, SafeRes);
		Report.bUsedHardwareRhi = Session.HasHardwareRhi();
		Session.PrepareFrameForComponents({ GCComp });

		FActualGpuMeshReadbackData IntactGeom;
		if (const FActualGpuMeshReadbackData* G = Session.GetOrReadGeometry(GCComp))
		{
			IntactGeom = *G;
		}

		FBox Bounds(ForceInit);
		for (int32 iv = 0; iv < IntactGeom.WorldPositions.Num(); ++iv)
		{
			if (!IntactGeom.ValidSectionVertexMask.IsValidIndex(iv) || IntactGeom.ValidSectionVertexMask[iv])
			{
				Bounds += IntactGeom.WorldPositions[iv];
			}
		}
		const FVector Center = Bounds.IsValid ? Bounds.GetCenter() : GCComp->GetComponentLocation();
		const float Span = Bounds.IsValid ? FMath::Max(static_cast<float>(Bounds.GetSize().GetMax()), 25.0f) : 60.0f;
		const FVector CamLoc = Center + FVector(0.0, Span * 2.2, Span * 0.25);
		const FRotator CamRot = (Center - CamLoc).Rotation();

		FAovFrame IntactAov, WokenAov;
		if (Session.HasHardwareRhi())
		{
			GCComp->ForceBrokenForCustomRenderer(false);
			Session.CaptureAovFrame({ GCComp }, CamLoc, CamRot, /*bOrtho=*/true, Span * 1.3f, /*bBase=*/true, /*bHdr=*/false, IntactAov);
			GCComp->ForceBrokenForCustomRenderer(true);
			Session.CaptureAovFrame({ GCComp }, CamLoc, CamRot, /*bOrtho=*/true, Span * 1.3f, /*bBase=*/true, /*bHdr=*/false, WokenAov);
			GCComp->ForceBrokenForCustomRenderer(false);
		}
		else
		{
			FCaptureSession::SoftwareRasterizeAovFrame({ &IntactGeom }, CamLoc, CamRot, /*bOrtho=*/true, Span * 1.3f, SafeRes, IntactAov);
			WokenAov = IntactAov;
		}

		const float MaxFgD = Span * 4.5f;
		auto IsValidGcFg = [MaxFgD](float Val) -> bool
		{
			return FMath::IsFinite(Val) && Val > 0.5f && Val < MaxFgD;
		};
		int32 PopSamples = 0;
		double PopSumMm = 0.0;
		if (IntactAov.DepthPixels.Num() == SafeRes * SafeRes && WokenAov.DepthPixels.Num() == SafeRes * SafeRes)
		{
			for (int32 y = 2; y < SafeRes - 2; ++y)
			{
				for (int32 x = 2; x < SafeRes - 2; ++x)
				{
					const int32 Idx = y * SafeRes + x;
					const float D0 = IntactAov.DepthPixels[Idx].R;
					const float D1 = WokenAov.DepthPixels[Idx].R;
					if (!IsValidGcFg(D0))
					{
						if (IsValidGcFg(IntactAov.DepthPixels[y * SafeRes + (x - 2)].R) && IsValidGcFg(IntactAov.DepthPixels[y * SafeRes + (x + 2)].R) &&
							IsValidGcFg(IntactAov.DepthPixels[(y - 2) * SafeRes + x].R) && IsValidGcFg(IntactAov.DepthPixels[(y + 2) * SafeRes + x].R))
						{
							++Report.IntactRootProxyPinholePixels;
						}
					}
					else if (IsValidGcFg(D1))
					{
						PopSumMm += FMath::Abs(D0 - D1) * 10.0;
						++PopSamples;
					}
				}
			}
		}
		if (PopSamples > 0)
		{
			Report.RootProxyToCollectionSurfacePopMm = static_cast<float>(PopSumMm / static_cast<double>(PopSamples));
		}
		if (Bounds.IsValid)
		{
			Report.FracturedShardDispersionSpanCm = static_cast<float>(Bounds.GetSize().Size());
		}

		if (!OptionalDiagnosticStripPngPath.IsEmpty() && IntactAov.Width > 0)
		{
			const FString Footer = FString::Printf(
				TEXT("DESTRUCTIBLE: PINHOLES=%d POP=%.2fMM INT_FALLBACK=%s SPAN=%.1fCM"),
				Report.IntactRootProxyPinholePixels,
				Report.RootProxyToCollectionSurfacePopMm,
				Report.bInternalFractureFaceFallbackDetected ? TEXT("YES") : TEXT("NO"),
				Report.FracturedShardDispersionSpanCm);

			if (ComposeDiagnosticStripPng(
				OptionalDiagnosticStripPngPath,
				IntactAov,
				&IntactGeom,
				nullptr,
				nullptr,
				nullptr,
				nullptr,
				Report.bFallbackMaterialDetected || Report.bInternalFractureFaceFallbackDetected,
				Footer))
			{
				Report.DiagnosticStripPngPath = FPaths::ConvertRelativePathToFull(OptionalDiagnosticStripPngPath);
			}
		}

		Report.bSuccess = (IntactGeom.WorldPositions.Num() > 0);
		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — Destructible] %s (RHI=%s) | IntactPinholes=%d ProxyToGCPop=%.2fmm InternalFaceFallback=%s DispersionSpan=%.1fcm"),
			*TargetGeometryCollectionOrComponent->GetName(),
			Report.bUsedHardwareRhi ? TEXT("GPU") : TEXT("CPU"),
			Report.IntactRootProxyPinholePixels,
			Report.RootProxyToCollectionSurfacePopMm,
			Report.bInternalFractureFaceFallbackDetected ? TEXT("YES") : TEXT("NO"),
			Report.FracturedShardDispersionSpanCm);

		return Report;
	}
}

#endif // ADO_WITH_GEOMETRY_COLLECTION

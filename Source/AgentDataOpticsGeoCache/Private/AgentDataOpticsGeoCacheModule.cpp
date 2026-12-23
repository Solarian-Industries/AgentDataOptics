// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Optional LoadingPhase=None adapter module for Unreal Engine's built-in GeometryCache plugin.
// Dynamically loaded by AgentDataOpticsEditor ONLY when GeometryCache is enabled in the project.

#include "ADO/ADO_GeoCacheImpl.inl"
#include "ADO/ADO_OptionalBackends.h"

#include "Modules/ModuleManager.h"

class FAgentDataOpticsGeoCacheModule : public IModuleInterface
{
public:
	virtual void StartupModule() override
	{
		ADO_NS::FGeoCacheBackendHooks Hooks;
		Hooks.CompareMeshToGeometryCache = &ADO_NS::GeoCacheImpl::CompareMeshToGeometryCacheImpl;
		ADO_NS::RegisterGeoCacheBackend(Hooks);
	}

	virtual void ShutdownModule() override
	{
		ADO_NS::UnregisterGeoCacheBackend();
	}
};

IMPLEMENT_MODULE(FAgentDataOpticsGeoCacheModule, AgentDataOpticsGeoCache)

#if WITH_DEV_AUTOMATION_TESTS

#include "Components/DynamicMeshComponent.h"
#include "DynamicMesh/DynamicMesh3.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GeometryCacheCodecV1.h"
#include "GeometryCacheTrackStreamable.h"
#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "PreviewScene.h"
#include "UObject/StrongObjectPtr.h"
#include <limits>

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADOGeometryCacheRmseTest,
	"AgentDataOptics.Deformation.GeometryCacheRmse",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADOGeometryCacheRmseTest::RunTest(const FString& Parameters)
{
	TestTrue(TEXT("GeometryCache optional backend is registered when GeometryCache plugin is enabled"), ADO_NS::IsGeoCacheBackendAvailable());

	FPreviewScene::ConstructionValues CV;
	CV.SetTransactional(false);
	CV.SetCreatePhysicsScene(false);
	FPreviewScene Scene(CV);
	UWorld* World = Scene.GetWorld();
	TestNotNull(TEXT("Preview world valid"), World);
	if (!World) return false;

	AActor* Host = World->SpawnActor<AActor>();
	UDynamicMeshComponent* BaseComp = NewObject<UDynamicMeshComponent>(Host, TEXT("BaseCyl"));
	Host->SetRootComponent(BaseComp);
	BaseComp->RegisterComponent();

	// Build procedural open cylinder (R=16 cm, Z=0..100 cm)
	if (UE::Geometry::FDynamicMesh3* DM = BaseComp->GetMesh())
	{
		DM->Clear();
		DM->EnableVertexNormals(FVector3f::UnitZ());
		constexpr int32 RadialSegs = 24;
		constexpr int32 HeightSegs = 16;
		TArray<int32> RingVerts;
		RingVerts.SetNum((HeightSegs + 1) * RadialSegs);
		for (int32 h = 0; h <= HeightSegs; ++h)
		{
			const double Z = 100.0 * static_cast<double>(h) / static_cast<double>(HeightSegs);
			for (int32 r = 0; r < RadialSegs; ++r)
			{
				const double A = (2.0 * PI * static_cast<double>(r)) / static_cast<double>(RadialSegs);
				const int32 VId = DM->AppendVertex(FVector3d(16.0 * FMath::Cos(A), 16.0 * FMath::Sin(A), Z));
				DM->SetVertexNormal(VId, FVector3f(static_cast<float>(FMath::Cos(A)), static_cast<float>(FMath::Sin(A)), 0.0f));
				RingVerts[h * RadialSegs + r] = VId;
			}
		}
		for (int32 h = 0; h < HeightSegs; ++h)
		{
			for (int32 r = 0; r < RadialSegs; ++r)
			{
				const int32 rNext = (r + 1) % RadialSegs;
				const int32 V00 = RingVerts[h * RadialSegs + r];
				const int32 V01 = RingVerts[h * RadialSegs + rNext];
				const int32 V10 = RingVerts[(h + 1) * RadialSegs + r];
				const int32 V11 = RingVerts[(h + 1) * RadialSegs + rNext];
				DM->AppendTriangle(V00, V10, V11);
				DM->AppendTriangle(V00, V11, V01);
			}
		}
		BaseComp->NotifyMeshUpdated();
	}

	TStrongObjectPtr<UGeometryCache> Cache(NewObject<UGeometryCache>(GetTransientPackage(), NAME_None, RF_Transient));
	UGeometryCacheCodecV1* Codec = NewObject<UGeometryCacheCodecV1>(Cache.Get(), NAME_None, RF_Transient);
	Codec->InitializeEncoder(0.001f, 16);
	UGeometryCacheTrackStreamable* Track = NewObject<UGeometryCacheTrackStreamable>(Cache.Get(), NAME_None, RF_Transient);
	Track->BeginCoding(Codec, false, false, false);

	FGeometryCacheMeshData SampleData;
	FBox3f SampleBox(ForceInit);
	if (const UE::Geometry::FDynamicMesh3* BaseDM = BaseComp->GetMesh())
	{
		const int32 NV = BaseDM->VertexCount();
		SampleData.Positions.Reserve(NV);
		SampleData.TangentsX.Reserve(NV);
		SampleData.TangentsZ.Reserve(NV);
		SampleData.TextureCoordinates.Reserve(NV);
		SampleData.ImportedVertexNumbers.Reserve(NV);
		TMap<int32, uint32> VIdToSeq;
		uint32 Seq = 0;
		for (int32 VId : BaseDM->VertexIndicesItr())
		{
			const FVector3d P = BaseDM->GetVertex(VId);
			const FVector3f Pf(static_cast<float>(P.X), static_cast<float>(P.Y), static_cast<float>(P.Z));
			const FVector3f N = BaseDM->GetVertexNormal(VId).GetSafeNormal();
			FVector3f TanX = FVector3f(-N.Y, N.X, 0.0f).GetSafeNormal();
			if (TanX.IsNearlyZero()) TanX = FVector3f::ForwardVector;
			SampleData.Positions.Add(Pf);
			SampleData.TangentsX.Add(FPackedNormal(TanX));
			SampleData.TangentsZ.Add(FPackedNormal(N));
			SampleData.TextureCoordinates.Add(FVector2f(0.5f, 0.5f));
			SampleData.ImportedVertexNumbers.Add(Seq);
			SampleBox += Pf;
			VIdToSeq.Add(VId, Seq++);
		}
		for (int32 TId : BaseDM->TriangleIndicesItr())
		{
			const UE::Geometry::FIndex3i Tri = BaseDM->GetTriangle(TId);
			SampleData.Indices.Add(VIdToSeq.FindRef(Tri.A));
			SampleData.Indices.Add(VIdToSeq.FindRef(Tri.B));
			SampleData.Indices.Add(VIdToSeq.FindRef(Tri.C));
		}
		SampleData.BoundingBox = SampleBox;
		SampleData.VertexInfo.bHasTangentX = true;
		SampleData.VertexInfo.bHasTangentZ = true;
		SampleData.VertexInfo.bHasUV0 = true;
		SampleData.VertexInfo.bHasImportedVertexNumbers = true;
		SampleData.VertexInfo.bConstantUV0 = false;
		SampleData.VertexInfo.bConstantIndices = false;
		FGeometryCacheMeshBatchInfo Batch;
		Batch.StartIndex = 0;
		Batch.NumTriangles = static_cast<uint32>(SampleData.Indices.Num() / 3);
		Batch.MaterialIndex = 0;
		SampleData.BatchesInfo.Add(Batch);
	}
	Track->AddMeshSample(SampleData, 0.0f, false);

	FGeometryCacheMeshData ShiftedData = SampleData;
	FBox3f ShiftedBox(ForceInit);
	for (FVector3f& P : ShiftedData.Positions) { P.X += 1.0f; ShiftedBox += P; }
	ShiftedData.BoundingBox = ShiftedBox;
	Track->AddMeshSample(ShiftedData, 1.0f / 30.0f, true);
	Track->EndCoding();
	Cache->AddTrack(Track);
	Cache->SetFrameStartEnd(0, 1);

	const FString GcPng = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("AgentDataOpticsTests/geocache_rmse.png"));
	IFileManager::Get().Delete(*GcPng, /*RequireExists=*/false, /*EvenReadOnly=*/true, /*Quiet=*/true);
	ON_SCOPE_EXIT
	{
		IFileManager::Get().Delete(*GcPng, /*RequireExists=*/false, /*EvenReadOnly=*/true, /*Quiet=*/true);
	};

	const ADO_NS::FGeometryCacheRmseReport ExactRep = ADO_NS::CompareMeshToGeometryCacheOptics(
		BaseComp, Cache.Get(), 0, 0.0f, 0, true, 1.0f, 2.0f, 160, GcPng);
	TestTrue(TEXT("Exact match GeometryCache RMSE passes"), ExactRep.bPassed);
	TestFalse(TEXT("DynamicMesh without render-to-DCC import vertex map falls back to spatial nearest-neighbor matching"), ExactRep.bUsedExactVertexIndexMatch);
	TestTrue(TEXT("Exact match RMSE <= 0.1 mm"), ExactRep.RmseMm <= 0.1f);
	TestTrue(TEXT("GeometryCache heatmap PNG emitted"), IFileManager::Get().FileExists(*ExactRep.DiagnosticStripPngPath));

	const ADO_NS::FGeometryCacheRmseReport FailRep = ADO_NS::CompareMeshToGeometryCacheOptics(
		BaseComp, Cache.Get(), 1, 0.0f, 0, true, 3.0f, 12.0f, 128, TEXT(""));
	TestFalse(TEXT("10 mm shifted GeometryCache fails"), FailRep.bPassed);
	TestEqual(TEXT("Failure code is GEOCACHE_RMSE_EXCEEDED"), FailRep.FailureCode, FString(TEXT("GEOCACHE_RMSE_EXCEEDED")));
	TestTrue(TEXT("Measured RMSE ~10 mm (9.5..10.5 mm)"), FailRep.RmseMm >= 9.5f && FailRep.RmseMm <= 10.5f);

	const ADO_NS::FGeometryCacheRmseReport NanTimeRep = ADO_NS::CompareMeshToGeometryCacheOptics(
		BaseComp, Cache.Get(), -1, std::numeric_limits<float>::quiet_NaN(), 0, true, 3.0f, 12.0f, 128, TEXT(""));
	TestFalse(TEXT("Non-finite SampleTimeSec with SampleIndex < 0 fails safely"), NanTimeRep.bPassed);
	TestEqual(TEXT("Non-finite SampleTimeSec emits GEOCACHE_INVALID_OR_EMPTY"), NanTimeRep.FailureCode, FString(TEXT("GEOCACHE_INVALID_OR_EMPTY")));

	// Default UE 5.9 GeometryCache import (bStoreImportedVertexNumbers=false) with reordered vertices but matching count:
	// must fall back to FSpatialPointCloud instead of blind 1:1 raw index pairing.
	TStrongObjectPtr<UGeometryCache> ReorderedCache(NewObject<UGeometryCache>(GetTransientPackage(), NAME_None, RF_Transient));
	UGeometryCacheCodecV1* ReorderedCodec = NewObject<UGeometryCacheCodecV1>(ReorderedCache.Get(), NAME_None, RF_Transient);
	ReorderedCodec->InitializeEncoder(0.001f, 16);
	UGeometryCacheTrackStreamable* ReorderedTrack = NewObject<UGeometryCacheTrackStreamable>(ReorderedCache.Get(), NAME_None, RF_Transient);
	ReorderedTrack->BeginCoding(ReorderedCodec, false, false, false);
	{
		FGeometryCacheMeshData ReorderedData = SampleData;
		const int32 N = ReorderedData.Positions.Num();
		for (int32 i = 0; i < N / 2; ++i)
		{
			Swap(ReorderedData.Positions[i], ReorderedData.Positions[N - 1 - i]);
			Swap(ReorderedData.TangentsX[i], ReorderedData.TangentsX[N - 1 - i]);
			Swap(ReorderedData.TangentsZ[i], ReorderedData.TangentsZ[N - 1 - i]);
			Swap(ReorderedData.TextureCoordinates[i], ReorderedData.TextureCoordinates[N - 1 - i]);
		}
		for (uint32& Idx : ReorderedData.Indices)
		{
			Idx = static_cast<uint32>(N - 1) - Idx;
		}
		ReorderedData.ImportedVertexNumbers.Reset();
		ReorderedData.VertexInfo.bHasImportedVertexNumbers = false;
		ReorderedTrack->AddMeshSample(ReorderedData, 0.0f, false);
	}
	ReorderedTrack->EndCoding();
	ReorderedCache->AddTrack(ReorderedTrack);
	ReorderedCache->SetFrameStartEnd(0, 0);

	const ADO_NS::FGeometryCacheRmseReport ReorderedRep = ADO_NS::CompareMeshToGeometryCacheOptics(
		BaseComp, ReorderedCache.Get(), 0, 0.0f, 0, true, 1.0f, 2.0f, 128, TEXT(""));
	TestTrue(TEXT("Reordered GeometryCache without ImportedVertexNumbers still passes via spatial point cloud"), ReorderedRep.bPassed);
	TestFalse(TEXT("Reordered GeometryCache without ImportedVertexNumbers does not assume raw 1:1 index match"), ReorderedRep.bUsedExactVertexIndexMatch);
	TestTrue(TEXT("Reordered GeometryCache RMSE <= 0.1 mm"), ReorderedRep.RmseMm <= 0.1f);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS

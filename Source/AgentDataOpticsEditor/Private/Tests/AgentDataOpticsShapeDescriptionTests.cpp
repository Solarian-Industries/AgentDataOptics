// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// The shape description lens on a flat panel with planted morphs: a clean dome, one with its top off the marker, one that
// stops at a step. The measuring itself is tested without the engine in tools/shape_description; this covers the asset side
// (morph data, marker lookup, comparison with an earlier mesh, bad input).

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "AgentDataOpticsSubsystem.h"

#include "Animation/MorphTarget.h"
#include "Animation/Skeleton.h"
#include "Components/SkeletalMeshComponent.h"
#include "GameFramework/Actor.h"
#include "AssetCompilingManager.h"
#include "BoneWeights.h"
#include "Editor.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkinnedAssetCommon.h"
#include "Materials/Material.h"
#include "MeshDescription.h"
#include "Misc/App.h"
#include "ReferenceSkeleton.h"
#include "Rendering/SkeletalMeshLODModel.h"
#include "Rendering/SkeletalMeshModel.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "RenderingThread.h"
#include "SkeletalMeshAttributes.h"
#include "UObject/StrongObjectPtr.h"

namespace ADOShapeDescriptionTestInternal
{
	static float Dome(float X, float Z, float Radius, float Depth)
	{
		const float R = (X * X + Z * Z) / (Radius * Radius);
		return R < 1.0f ? Depth * FMath::Cube(1.0f - R) * (1.0f + 1.5f * R) : 0.0f;
	}

	/** An upright panel facing +Y, 36 x 36 cm, points 0.6 cm apart, centred on Z = 100. */
	static TStrongObjectPtr<USkeletalMesh> BuildPanel(const TCHAR* Name, USkeleton* Skeleton, bool bOtherDiagonal = false)
	{
		TStrongObjectPtr<USkeletalMesh> Mesh(NewObject<USkeletalMesh>(GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), USkeletalMesh::StaticClass(), Name), RF_Transient));
		Mesh->SetSkeleton(Skeleton);
		Mesh->GetRefSkeleton() = Skeleton->GetReferenceSkeleton();
		Mesh->CalculateInvRefMatrices();
		Mesh->GetMaterials().Add(FSkeletalMaterial(UMaterial::GetDefaultMaterial(MD_Surface), true, false, TEXT("Mat0"), TEXT("Mat0")));
		FSkeletalMeshLODInfo& LodInfo = Mesh->AddLODInfo();
		LodInfo.bAllowCPUAccess = true;
		LodInfo.BuildSettings.bRecomputeNormals = true;
		LodInfo.BuildSettings.bRecomputeTangents = true;
		LodInfo.ReductionSettings.NumOfTrianglesPercentage = 1.0f;
		LodInfo.ReductionSettings.NumOfVertPercentage = 1.0f;
		if (FSkeletalMeshModel* Model = Mesh->GetImportedModel(); Model && Model->LODModels.Num() == 0) Model->LODModels.Add(new FSkeletalMeshLODModel());

		FMeshDescription Description;
		FSkeletalMeshAttributes Attributes(Description);
		Attributes.Register();
		const FReferenceSkeleton& Ref = Mesh->GetRefSkeleton();
		for (int32 B = 0; B < Ref.GetRawBoneNum(); ++B)
		{
			const FBoneID Id = Attributes.CreateBone();
			Attributes.GetBoneNames()[Id] = Ref.GetBoneName(B);
			Attributes.GetBoneParentIndices()[Id] = Ref.GetRawParentIndex(B);
			Attributes.GetBonePoses()[Id] = Ref.GetRawRefBonePose()[B];
		}
		const FPolygonGroupID Group = Description.CreatePolygonGroup();
		Attributes.GetPolygonGroupMaterialSlotNames()[Group] = TEXT("Mat0");
		Attributes.GetVertexInstanceUVs().SetNumChannels(1);
		constexpr int32 N = 60;
		TArray<FVertexID> Grid;
		for (int32 Z = 0; Z <= N; ++Z)
		{
			for (int32 X = 0; X <= N; ++X)
			{
				const FVertexID V = Description.CreateVertex();
				Description.GetVertexPositions()[V] = FVector3f(-18.0f + 0.6f * X, 0.0f, 82.0f + 0.6f * Z);
				Attributes.GetVertexSkinWeights().Set(V, UE::AnimationCore::FBoneWeights::Create({UE::AnimationCore::FBoneWeight(0, 1.0f)}));
				Grid.Add(V);
			}
		}
		const auto AddTriangle = [&](int32 A, int32 B, int32 C)
		{
			TArray<FVertexInstanceID> Corners;
			for (int32 V : {A, B, C})
			{
				const FVertexInstanceID Id = Description.CreateVertexInstance(Grid[V]);
				Attributes.GetVertexInstanceUVs().Set(Id, 0, FVector2f(static_cast<float>(V % (N + 1)) / N, static_cast<float>(V / (N + 1)) / N));
				Corners.Add(Id);
			}
			Description.CreateTriangle(Group, Corners);
		};
		for (int32 Z = 0; Z < N; ++Z)
		{
			for (int32 X = 0; X < N; ++X)
			{
				const int32 A = Z * (N + 1) + X;
				AddTriangle(A, A + 1, bOtherDiagonal ? A + N + 2 : A + N + 1);
				if (bOtherDiagonal) AddTriangle(A, A + N + 2, A + N + 1); else AddTriangle(A + 1, A + N + 2, A + N + 1);
			}
		}
		Mesh->CreateMeshDescription(0, MoveTemp(Description));
		Mesh->CommitMeshDescription(0);
		Mesh->Build();
		FAssetCompilingManager::Get().FinishAllCompilation();
		return Mesh;
	}

	static void AddMorph(USkeletalMesh* Mesh, const TCHAR* Name, TFunctionRef<float(float X, float Z)> Height)
	{
		const FPositionVertexBuffer& Positions = Mesh->GetResourceForRendering()->LODRenderData[0].StaticVertexBuffers.PositionVertexBuffer;
		UMorphTarget* Morph = NewObject<UMorphTarget>(Mesh, FName(Name));
		TArray<FMorphTargetLODModel>& Models = Morph->GetMorphLODModels();
		Models.SetNum(1);
		Models[0].NumBaseMeshVerts = static_cast<int32>(Positions.GetNumVertices());
		Models[0].bGeneratedByEngine = false;
		Models[0].SectionIndices.Add(0);
		for (uint32 V = 0; V < Positions.GetNumVertices(); ++V)
		{
			const FVector3f P = Positions.VertexPosition(V);
			const float H = Height(P.X, P.Z - 100.0f);
			if (FMath::Abs(H) < 1.0e-4f) continue;
			FMorphTargetDelta Delta;
			Delta.SourceIdx = V;
			Delta.PositionDelta = FVector3f(0.0f, H, 0.0f);
			Delta.TangentZDelta = FVector3f::ZeroVector;
			Models[0].Vertices.Add(Delta);
		}
		if (FApp::CanEverRender())
		{
			Mesh->ReleaseResources();
			Mesh->ReleaseResourcesFence.Wait();
		}
		Mesh->RegisterMorphTarget(Morph, /*bInvalidateRenderData=*/false);
		Mesh->InitMorphTargets();
		if (FApp::CanEverRender())
		{
			Mesh->InitResources();
			FlushRenderingCommands();
		}
	}

	static bool HasNote(const FADOShapeDescriptionReport& Report, const TCHAR* Code)
	{
		return Report.Notes.ContainsByPredicate([Code](const FADOShapeNote& Note) { return Note.Code == Code; });
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAgentDataOpticsShapeDescriptionTest,
	"AgentDataOptics.Morphology.ShapeDescription",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAgentDataOpticsShapeDescriptionTest::RunTest(const FString& Parameters)
{
	using namespace ADOShapeDescriptionTestInternal;
	UAgentDataOpticsSubsystem* Lens = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
	if (!TestNotNull(TEXT("UAgentDataOpticsSubsystem available"), Lens)) return false;

	TStrongObjectPtr<USkeleton> Skeleton(NewObject<USkeleton>(GetTransientPackage(), NAME_None, RF_Transient));
	{
		FReferenceSkeletonModifier Modifier(Skeleton.Get());
		Modifier.Add(FMeshBoneInfo(TEXT("root"), TEXT("root"), INDEX_NONE), FTransform::Identity);
		Modifier.Add(FMeshBoneInfo(TEXT("marker"), TEXT("marker"), 0), FTransform(FVector(0.0, 0.5, 100.0)));
	}
	Skeleton->EnsureBoneTreeMatchesReferenceSkeleton();
	const TStrongObjectPtr<USkeletalMesh> Mesh = BuildPanel(TEXT("ShapePanel"), Skeleton.Get());
	const TStrongObjectPtr<USkeletalMesh> Earlier = BuildPanel(TEXT("ShapePanelEarlier"), Skeleton.Get());
	AddMorph(Mesh.Get(), TEXT("Clean"), [](float X, float Z) { return Dome(X, Z, 10.0f, 4.0f); });
	AddMorph(Mesh.Get(), TEXT("OffTop"), [](float X, float Z) { return Dome(X - 3.0f, Z, 10.0f, 4.0f); });
	AddMorph(Mesh.Get(), TEXT("Step"), [](float X, float Z) { return X * X + Z * Z < 81.0f ? 0.5f + Dome(X, Z, 10.0f, 1.5f) : 0.0f; });
	AddMorph(Mesh.Get(), TEXT("Crease"), [](float X, float Z) { return 5.0f * FMath::Clamp((8.0f - FMath::Sqrt(X * X + Z * Z)) / 3.0f, 0.0f, 1.0f); });
	AddMorph(Earlier.Get(), TEXT("Clean"), [](float X, float Z) { return Dome(X, Z, 10.0f, 3.0f); });

	const FADOShapeDescriptionReport Clean = Lens->DescribeMorphShape(Mesh.Get(), TEXT("Clean:0.5,Clean"), TEXT(""), TEXT("marker"));
	AddInfo(Clean.Description);
	TestTrue(FString::Printf(TEXT("Clean dome measured (%s)"), *Clean.SummaryLog), Clean.bPassed);
	TestEqual(TEXT("One region at two sizes"), Clean.Regions.Num(), 2);
	TestEqual(TEXT("Nothing stands out on a clean dome"), Clean.Notes.Num(), 0);
	if (Clean.Regions.Num() == 2)
	{
		// Integral of the dome: pi R^2 D (1/4 + 1.5/20)
		const float TrueMl = PI * 100.0f * 4.0f * 0.325f;
		TestTrue(FString::Printf(TEXT("Volume %.0f mL is within 2%% of %.0f"), Clean.Regions[1].VolumeMl, TrueMl), FMath::IsNearlyEqual(Clean.Regions[1].VolumeMl, TrueMl, 0.02f * TrueMl));
		TestTrue(TEXT("Half the morph gives half the volume"), FMath::IsNearlyEqual(Clean.Regions[0].VolumeMl, 0.5f * TrueMl, 0.02f * TrueMl));
		TestTrue(FString::Printf(TEXT("Top sits at the marker (%.2f, %.2f)"), Clean.Regions[1].TopOffsetOutCm, Clean.Regions[1].TopOffsetUpCm), FMath::Abs(Clean.Regions[1].TopOffsetOutCm) < 0.2f && FMath::Abs(Clean.Regions[1].TopOffsetUpCm) < 0.2f);
	}
	TestEqual(TEXT("Growth line between the two sizes"), Clean.Growth.Num(), 1);

	const FADOShapeDescriptionReport OffTop = Lens->DescribeMorphShape(Mesh.Get(), TEXT("OffTop"), TEXT(""), TEXT("0 0 100"));
	TestTrue(TEXT("Top 3 cm off the marker is noted"), HasNote(OffTop, TEXT("SHAPE_MARKER_OFF_TOP")));
	if (OffTop.Regions.Num() == 1) TestTrue(FString::Printf(TEXT("Offset %.1f cm is about 3"), OffTop.Regions[0].TopOffsetOutCm), FMath::IsNearlyEqual(FMath::Abs(OffTop.Regions[0].TopOffsetOutCm), 3.0f, 0.4f));

	const FADOShapeDescriptionReport Step = Lens->DescribeMorphShape(Mesh.Get(), TEXT("Step"));
	TestTrue(TEXT("Step at the edge is noted"), HasNote(Step, TEXT("SHAPE_EDGE_OUTLINE")));

	const FADOShapeDescriptionReport Crease = Lens->DescribeMorphShape(Mesh.Get(), TEXT("Crease"));
	TestTrue(TEXT("A sharp crease is noted"), HasNote(Crease, TEXT("SHAPE_SHARP_BEND")));
	if (Crease.Regions.Num() == 1)
	{
		const FADOShapeRegionSample& Region = Crease.Regions[0];
		TestTrue(FString::Printf(TEXT("The crease turns %.0f deg, more than the limit"), Region.SharpBendDeg), Region.SharpBendDeg > 55.0f && Crease.SummaryJson.Contains(TEXT("sharp_bend_deg")));
		TestTrue(FString::Printf(TEXT("Its foot turns inward %.0f deg, and no face is turned over"), Region.CreaseDeg), Region.CreaseDeg > 40.0f && Region.FoldedFaces == 0 && Crease.SummaryJson.Contains(TEXT("crease_deg")) && Crease.SummaryJson.Contains(TEXT("folded_faces")));
		TestTrue(TEXT("One form has no skin between a pair to report"), !Region.bHasBridge && !Crease.SummaryJson.Contains(TEXT("bridge_cm")));
		TestEqual(TEXT("Fold numbers are in the JSON only when there is a fold"), Crease.SummaryJson.Contains(TEXT("fold_inner_end_cm")), Region.bHasFold);
	}

	const FADOShapeDescriptionReport FromClean = Lens->DescribeMorphShape(Mesh.Get(), TEXT("Clean"), TEXT("Clean"));
	TestEqual(TEXT("A morph measured against itself moves nothing"), FromClean.FailureCode, FString(TEXT("SHAPE_NOTHING_MOVES")));

	const FADOShapeDescriptionReport Compared = Lens->DescribeMorphShape(Mesh.Get(), TEXT("Clean"), TEXT(""), TEXT(""), nullptr, Earlier.Get());
	TestTrue(TEXT("Change in depth since the earlier mesh is listed"), Compared.ChangesFromEarlier.Num() == 1 && Compared.ChangesFromEarlier[0].Contains(TEXT("depth 3.0 to 4.0 cm")));

	const TStrongObjectPtr<USkeletalMesh> Rewired = BuildPanel(TEXT("ShapePanelRewired"), Skeleton.Get(), /*bOtherDiagonal=*/true);
	AddMorph(Rewired.Get(), TEXT("Clean"), [](float X, float Z) { return Dome(X, Z, 10.0f, 3.0f); });
	TestEqual(TEXT("An earlier mesh with other triangles is refused"), Lens->DescribeMorphShape(Mesh.Get(), TEXT("Clean"), TEXT(""), TEXT(""), nullptr, Rewired.Get()).FailureCode, FString(TEXT("SHAPE_TOPOLOGY_MISMATCH")));
	TestEqual(TEXT("A reference mesh with other triangles is refused"), Lens->DescribeMorphShape(Mesh.Get(), TEXT("Clean"), TEXT(""), TEXT(""), Rewired.Get()).FailureCode, FString(TEXT("SHAPE_TOPOLOGY_MISMATCH")));

	AddMorph(Mesh.Get(), TEXT("Sunk"), [](float X, float Z) { return -Dome(X, Z, 10.0f, 4.0f); });
	const FADOShapeDescriptionReport Sunk = Lens->DescribeMorphShape(Mesh.Get(), TEXT("Sunk"));
	TestTrue(TEXT("A sinking morph is not reported as growth"), Sunk.Regions.Num() == 1 && Sunk.Regions[0].DepthCm == 0.0f && Sunk.Regions[0].VolumeMl < 0.0f);

	UMorphTarget* NoData = NewObject<UMorphTarget>(Mesh.Get(), TEXT("NoData"));
	// Data at LOD 1 only: the engine refuses to register a morph that is empty everywhere
	NoData->GetMorphLODModels().SetNum(2);
	{
		FMorphTargetDelta Delta;
		Delta.SourceIdx = 0;
		Delta.PositionDelta = FVector3f(0.0f, 1.0f, 0.0f);
		Delta.TangentZDelta = FVector3f::ZeroVector;
		NoData->GetMorphLODModels()[1].NumBaseMeshVerts = 1;
		NoData->GetMorphLODModels()[1].SectionIndices.Add(0);
		NoData->GetMorphLODModels()[1].Vertices.Add(Delta);
	}
	Mesh->RegisterMorphTarget(NoData, /*bInvalidateRenderData=*/false);
	Mesh->InitMorphTargets(); // so that the lens finds it by name
	const FADOShapeDescriptionReport NoLodData = Lens->DescribeMorphShape(Mesh.Get(), TEXT("Clean,NoData"));
	TestEqual(TEXT("A morph without data at this LOD is refused"), NoLodData.FailureCode, FString(TEXT("SHAPE_NO_TIERS")));
	TestTrue(FString::Printf(TEXT("and the reason is the LOD, not a missing morph (%s)"), *NoLodData.SummaryLog), NoLodData.SummaryLog.Contains(TEXT("has no data at LOD 0")));
	TestEqual(TEXT("An unreadable weight is refused"), Lens->DescribeMorphShape(Mesh.Get(), TEXT("Clean:half")).FailureCode, FString(TEXT("SHAPE_NO_TIERS")));

	// An actor whose face has more morphs than its body: the mesh that has the named morph is the one described
	const TStrongObjectPtr<USkeletalMesh> Face = BuildPanel(TEXT("ShapePanelFace"), Skeleton.Get());
	for (int32 I = 0; I < 8; ++I) AddMorph(Face.Get(), *FString::Printf(TEXT("Face%d"), I), [](float X, float Z) { return Dome(X, Z, 5.0f, 1.0f); });
	const TStrongObjectPtr<AActor> Actor(NewObject<AActor>(GetTransientPackage(), NAME_None, RF_Transient));
	for (USkeletalMesh* Part : {Face.Get(), Mesh.Get()})
	{
		USkeletalMeshComponent* Component = NewObject<USkeletalMeshComponent>(Actor.Get(), NAME_None, RF_Transient);
		Component->SetSkeletalMesh(Part);
		Actor->AddOwnedComponent(Component);
	}
	const FADOShapeDescriptionReport FromActor = Lens->DescribeMorphShape(Actor.Get(), TEXT("Clean"));
	TestTrue(FString::Printf(TEXT("The body is picked, not the face (%s)"), *FromActor.SummaryLog), FromActor.bPassed && FromActor.TargetName == Mesh->GetName());

	TestEqual(TEXT("No target"), Lens->DescribeMorphShape(nullptr, TEXT("Clean")).FailureCode, FString(TEXT("SHAPE_INVALID_TARGET")));
	TestEqual(TEXT("Unknown morph"), Lens->DescribeMorphShape(Mesh.Get(), TEXT("Missing")).FailureCode, FString(TEXT("SHAPE_NO_TIERS")));
	TestEqual(TEXT("Unknown marker bone"), Lens->DescribeMorphShape(Mesh.Get(), TEXT("Clean"), TEXT(""), TEXT("missing_bone")).FailureCode, FString(TEXT("SHAPE_MARKER_NOT_FOUND")));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS

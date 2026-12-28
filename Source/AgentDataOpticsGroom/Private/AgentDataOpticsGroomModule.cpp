// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Optional LoadingPhase=None adapter module for Unreal Engine's built-in HairStrands plugin.
// Dynamically loaded by AgentDataOpticsEditor ONLY when HairStrands is enabled in the project.

#include "AgentDataOpticsGroomModule.h"

#include "ADO/ADO_Groom.h"
#include "ADO/ADO_GroomImpl.inl"
#include "ADO/ADO_OptionalBackends.h"

#include "Modules/ModuleManager.h"

void FAgentDataOpticsGroomModule::StartupModule()
{
	ADO_NS::FGroomBackendHooks Hooks;
	Hooks.InspectGroom = &ADO_NS::GroomImpl::InspectGroomDataOpticsImpl;
	Hooks.ReadStrands = &ADO_NS::GroomImpl::ReadActualGpuGroomStrandsImpl;
	Hooks.InspectGroomAsset = &ADO_NS::GroomImpl::InspectGroomAssetImpl;
	Hooks.AuditGroomCardBindingAndRbfHealth = &ADO_NS::GroomImpl::AuditGroomCardBindingAndRbfHealthImpl;
	Hooks.AutoFixMetaHumanMediumGroomCardBinding = &ADO_NS::GroomImpl::AutoFixMetaHumanMediumGroomCardBindingImpl;
	Hooks.DoesMaterialSlotRequireHairStrandsUsage = &ADO_NS::GroomImpl::DoesGroomMaterialSlotRequireHairStrandsUsageImpl;
	Hooks.HasZeroRbfGlobalInterpCrashHazard = &ADO_NS::GroomImpl::HasZeroRbfGlobalInterpolationRdgCrashHazardImpl;
	Hooks.RebuildBindingAndRefreshComponent = &ADO_NS::GroomImpl::RebuildGroomBindingAndRefreshComponentImpl;
	Hooks.AuditGroomGravityDrape = &ADO_NS::GroomImpl::AuditGroomGravityDrapeOpticsImpl;
	ADO_NS::RegisterGroomBackend(Hooks);
}

void FAgentDataOpticsGroomModule::ShutdownModule()
{
	ADO_NS::UnregisterGroomBackend();
}

IMPLEMENT_MODULE(FAgentDataOpticsGroomModule, AgentDataOpticsGroom)

#if WITH_DEV_AUTOMATION_TESTS

#include "Animation/Skeleton.h"
#include "AssetCompilingManager.h"
#include "BoneWeights.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkinnedAssetCommon.h"
#include "Engine/StaticMesh.h"
#include "HAL/FileManager.h"
#include "Materials/Material.h"
#include "MeshDescription.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "PreviewScene.h"
#include "ReferenceSkeleton.h"
#include "Rendering/SkeletalMeshLODModel.h"
#include "Rendering/SkeletalMeshModel.h"
#include "SkeletalMeshAttributes.h"
#include "StaticMeshAttributes.h"
#include "UObject/StrongObjectPtr.h"

namespace ADOGroomTestHelpers
{
	USkeletalMesh* BuildTestScalpDomeSkeletalMesh(const FString& Name, float RadiusCm = 12.0f)
	{
		USkeleton* Skel = NewObject<USkeleton>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), USkeleton::StaticClass(), FName(*(Name + TEXT("_Skel")))),
			RF_Transient);
		{
			FReferenceSkeletonModifier Mod(Skel);
			Mod.Add(FMeshBoneInfo(TEXT("root"), TEXT("root"), INDEX_NONE), FTransform::Identity);
			Mod.Add(FMeshBoneInfo(TEXT("head"), TEXT("head"), 0), FTransform::Identity);
		}

		USkeletalMesh* Mesh = NewObject<USkeletalMesh>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), USkeletalMesh::StaticClass(), FName(*Name)),
			RF_Transient);
		Mesh->SetSkeleton(Skel);
		Mesh->GetRefSkeleton() = Skel->GetReferenceSkeleton();
		Mesh->CalculateInvRefMatrices();
		Mesh->GetMaterials().Add(FSkeletalMaterial(UMaterial::GetDefaultMaterial(MD_Surface), true, false, TEXT("Scalp"), TEXT("Scalp")));
		FSkeletalMeshLODInfo& LodInfo = Mesh->AddLODInfo();
		LodInfo.BuildSettings.bRecomputeNormals = false;
		LodInfo.BuildSettings.bRecomputeTangents = false;
		if (FSkeletalMeshModel* ImportedModel = Mesh->GetImportedModel())
		{
			if (ImportedModel->LODModels.Num() == 0)
			{
				ImportedModel->LODModels.Add(new FSkeletalMeshLODModel());
			}
		}

		FMeshDescription MD;
		FSkeletalMeshAttributes Attrs(MD);
		Attrs.Register();
		{
			const FReferenceSkeleton& Ref = Mesh->GetRefSkeleton();
			auto BNames = Attrs.GetBoneNames();
			auto BParents = Attrs.GetBoneParentIndices();
			auto BPoses = Attrs.GetBonePoses();
			for (int32 b = 0; b < Ref.GetRawBoneNum(); ++b)
			{
				const FBoneID BID = Attrs.CreateBone();
				BNames[BID] = Ref.GetBoneName(b);
				BParents[BID] = Ref.GetRawParentIndex(b);
				BPoses[BID] = Ref.GetRawRefBonePose()[b];
			}
		}

		const FPolygonGroupID PG = MD.CreatePolygonGroup();
		Attrs.GetPolygonGroupMaterialSlotNames()[PG] = TEXT("Scalp");
		TVertexAttributesRef<FVector3f> VPos = MD.GetVertexPositions();
		FSkinWeightsVertexAttributesRef VSW = Attrs.GetVertexSkinWeights();
		TVertexInstanceAttributesRef<FVector3f> INorm = Attrs.GetVertexInstanceNormals();
		TVertexInstanceAttributesRef<FVector3f> ITan = Attrs.GetVertexInstanceTangents();
		TVertexInstanceAttributesRef<FVector2f> IUV = Attrs.GetVertexInstanceUVs();
		IUV.SetNumChannels(1);
		const UE::AnimationCore::FBoneWeights HeadWeight = UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(1, 1.0f) });

		// 3D hemispherical scalp dome (radius 12 cm, matching the 80 test strands)
		constexpr int32 Rings = 6;
		constexpr int32 Segs = 16;
		TArray<FVertexID> Grid;
		Grid.SetNum((Rings + 1) * Segs);
		for (int32 r = 0; r <= Rings; ++r)
		{
			const float Elev = FMath::Lerp(0.05f, 1.45f, static_cast<float>(r) / static_cast<float>(Rings));
			for (int32 s = 0; s < Segs; ++s)
			{
				const float Az = (2.0f * PI * static_cast<float>(s)) / static_cast<float>(Segs);
				const FVector3f Dir(FMath::Cos(Elev) * FMath::Cos(Az), FMath::Cos(Elev) * FMath::Sin(Az), FMath::Sin(Elev));
				const FVertexID VID = MD.CreateVertex();
				VPos[VID] = Dir * RadiusCm;
				VSW.Set(VID, HeadWeight);
				Grid[r * Segs + s] = VID;
			}
		}

		auto MkInst = [&](FVertexID V)
		{
			const FVertexInstanceID Inst = MD.CreateVertexInstance(V);
			const FVector3f N = VPos[V].GetSafeNormal();
			INorm[Inst] = N;
			ITan[Inst] = FVector3f(-N.Y, N.X, 0.0f).GetSafeNormal();
			IUV.Set(Inst, 0, FVector2f(0.5f, 0.5f));
			return Inst;
		};
		for (int32 r = 0; r < Rings; ++r)
		{
			for (int32 s = 0; s < Segs; ++s)
			{
				const int32 NextS = (s + 1) % Segs;
				MD.CreateTriangle(PG, { MkInst(Grid[r * Segs + s]), MkInst(Grid[r * Segs + NextS]), MkInst(Grid[(r + 1) * Segs + NextS]) });
				MD.CreateTriangle(PG, { MkInst(Grid[r * Segs + s]), MkInst(Grid[(r + 1) * Segs + NextS]), MkInst(Grid[(r + 1) * Segs + s]) });
			}
		}

		Mesh->CreateMeshDescription(0, MoveTemp(MD));
		Mesh->CommitMeshDescription(0);
		Mesh->Build();
		FAssetCompilingManager::Get().FinishAllCompilation();
		return Mesh;
	}

	UGroomAsset* BuildCollapsedCardGroomAsset(const FString& Name, float RadiusCm = 12.0f)
	{
		UGroomAsset* GroomAsset = NewObject<UGroomAsset>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UGroomAsset::StaticClass(), FName(*Name)),
			RF_Transient);

		FHairDescription HairDesc;
		constexpr int32 NumStrands = 80;
		constexpr int32 VertsPerStrand = 4;

		for (int32 s = 0; s < NumStrands; ++s)
		{
			const FStrandID StrandID = HairDesc.AddStrand();
			SetHairStrandAttribute(HairDesc, StrandID, HairAttribute::Strand::VertexCount, VertsPerStrand);
			SetHairStrandAttribute(HairDesc, StrandID, HairAttribute::Strand::GroupID, 0);
			SetHairStrandAttribute(HairDesc, StrandID, HairAttribute::Strand::Guide, 0);

			const float Az = (2.0f * PI * static_cast<float>(s)) / static_cast<float>(NumStrands);
			const float Elev = 0.25f + 0.9f * (static_cast<float>(s % 8) / 7.0f);
			const FVector3f RootDir(
				FMath::Cos(Elev) * FMath::Cos(Az),
				FMath::Cos(Elev) * FMath::Sin(Az),
				FMath::Sin(Elev));
			const FVector3f RootPos = RootDir * RadiusCm;

			for (int32 v = 0; v < VertsPerStrand; ++v)
			{
				const FVertexID VID = HairDesc.AddVertex();
				const FVector3f Pt = RootPos + RootDir * (static_cast<float>(v) * 1.5f) + FVector3f(0.0f, 0.0f, -static_cast<float>(v) * 2.0f);
				SetHairVertexAttribute(HairDesc, VID, HairAttribute::Vertex::Position, Pt);
			}
		}

		GroomAsset->CommitHairDescription(MoveTemp(HairDesc), EHairDescriptionType::Source);
		GroomAsset->SetNumGroup(1, true, true);
		GroomAsset->SetEnableGlobalInterpolation(true);

		{
			FHairGroupsInterpolation& GI = GroomAsset->GetHairGroupsInterpolation()[0];
			GI.InterpolationSettings.GuideType = EGroomGuideType::Generated;
			GI.InterpolationSettings.HairToGuideDensity = 0.25f;
			GI.DecimationSettings.CurveDecimation = 0.0005f;
			GI.DecimationSettings.VertexDecimation = 0.25f;
		}
		{
			FHairGroupsLOD& GL = GroomAsset->GetHairGroupsLOD()[0];
			GL.LODs.Reset();
			FHairLODSettings CardLod;
			CardLod.bVisible = true;
			CardLod.GeometryType = EGroomGeometryType::Cards;
			CardLod.GlobalInterpolation = EGroomOverrideType::Enable;
			CardLod.ScreenSize = 1.0f;
			GL.LODs.Add(CardLod);
		}
		GroomAsset->CacheDerivedDatas();
		return GroomAsset;
	}

	UGroomBindingAsset* BuildRealGroomBinding(const FString& Name, UGroomAsset* GroomAsset, USkeletalMesh* TargetMesh)
	{
		UGroomBindingAsset* Binding = NewObject<UGroomBindingAsset>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UGroomBindingAsset::StaticClass(), FName(*Name)),
			RF_Transient);
		Binding->SetGroomBindingType(EGroomBindingMeshType::SkeletalMesh);
		Binding->SetGroom(GroomAsset);
		Binding->SetTargetSkeletalMesh(TargetMesh);
		Binding->SetNumInterpolationPoints(100);
		Binding->Build();
		FAssetCompilingManager::Get().FinishCompilationForObjects({ Binding });
		return Binding;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADOGroomOptionalBackendTest,
	"AgentDataOptics.Groom.OptionalBackendRegistration",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADOGroomOptionalBackendTest::RunTest(const FString& Parameters)
{
	TestTrue(TEXT("Groom optional backend is registered when HairStrands is enabled"), ADO_NS::IsGroomBackendAvailable());

	FPreviewScene::ConstructionValues CV;
	CV.SetTransactional(false);
	CV.SetCreatePhysicsScene(false);
	FPreviewScene Scene(CV);
	UWorld* World = Scene.GetWorld();
	TestNotNull(TEXT("Preview world valid"), World);
	if (!World) return false;

	AActor* Host = World->SpawnActor<AActor>();
	UGroomComponent* GroomComp = NewObject<UGroomComponent>(Host, TEXT("EmptyTestGroom"));
	Host->SetRootComponent(GroomComp);
	GroomComp->RegisterComponent();

	const ADO_NS::FGroomValidationReport Rep = ADO_NS::GroomImpl::InspectGroomDataOpticsImpl(GroomComp, nullptr, 128, TEXT(""));
	TestFalse(TEXT("Groom summary does NOT say GROOM_PLUGIN_NOT_ENABLED"), Rep.SummaryLog.Contains(TEXT("GROOM_PLUGIN_NOT_ENABLED")));
	TestTrue(TEXT("Empty GroomComponent has no false-positive fallback material error"), Rep.bHairMaterialValid);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADOGroomMediumCardBindingCollapseAndAutoFixTest,
	"AgentDataOptics.Groom.MediumCardBindingCollapseAndAutoFix",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADOGroomMediumCardBindingCollapseAndAutoFixTest::RunTest(const FString& Parameters)
{
	// 1. Validate Jacobi 3x3 non-coplanar thickness math
	{
		const TArray<FVector> ThreeCoplanar = {
			FVector(0.0, 0.0, 0.0), FVector(10.0, 0.0, 0.0), FVector(0.0, 10.0, 0.0)
		};
		TestTrue(TEXT("3 points have 0.0 cm non-coplanar thickness"),
			ADO_NS::GroomImpl::ComputeRbfSmallestPrincipalExtentCm(ThreeCoplanar) <= 1e-4f);

		const TArray<FVector> EightTiltedPlane = {
			FVector(0.0, 0.0, 0.0), FVector(10.0, 0.0, 10.0), FVector(0.0, 10.0, 0.0), FVector(10.0, 10.0, 10.0),
			FVector(5.0, 5.0, 5.0), FVector(2.0, 8.0, 2.0), FVector(8.0, 2.0, 8.0), FVector(4.0, 6.0, 4.0)
		};
		TestTrue(TEXT("8 coplanar tilted points have ~0 cm thickness"),
			ADO_NS::GroomImpl::ComputeRbfSmallestPrincipalExtentCm(EightTiltedPlane) < 1e-3f);

		const TArray<FVector> Dome3D = {
			FVector(10.0, 0.0, 0.0), FVector(-10.0, 0.0, 0.0), FVector(0.0, 10.0, 0.0), FVector(0.0, -10.0, 0.0),
			FVector(6.0, 6.0, 6.0), FVector(-6.0, 6.0, 6.0), FVector(6.0, -6.0, 6.0), FVector(0.0, 0.0, 10.0)
		};
		TestTrue(TEXT("3D dome RBF samples have > 4 cm non-coplanar thickness"),
			ADO_NS::GroomImpl::ComputeRbfSmallestPrincipalExtentCm(Dome3D) > 4.0f);
	}

	// 2. Null component fails cleanly with GROOM_BINDING_INVALID_COMPONENT
	{
		const ADO_NS::FGroomBindingAuditReport NullRep = ADO_NS::AuditGroomCardBindingAndRbfHealth(nullptr);
		TestFalse(TEXT("Null component fails Groom binding audit"), NullRep.bPassed);
		TestTrue(TEXT("Null component emits GROOM_BINDING_INVALID_COMPONENT"),
			NullRep.FailureCodes.Contains(TEXT("GROOM_BINDING_INVALID_COMPONENT")));
	}

	FPreviewScene::ConstructionValues CV;
	CV.SetTransactional(false);
	CV.SetCreatePhysicsScene(false);
	FPreviewScene Scene(CV);
	UWorld* World = Scene.GetWorld();
	TestNotNull(TEXT("Preview world valid"), World);
	if (!World) return false;

	// Build a real procedural 12 cm scalp dome USkeletalMesh so UE 5.9's actual FGroomBindingBuilder runs end-to-end
	TStrongObjectPtr<USkeletalMesh> ScalpMesh(ADOGroomTestHelpers::BuildTestScalpDomeSkeletalMesh(TEXT("ADO_TestScalpDomeMesh"), 12.0f));
	TestNotNull(TEXT("Procedural scalp SkeletalMesh built"), ScalpMesh.Get());
	if (!ScalpMesh.IsValid()) return false;

	// 3. Path 1: Real GroomAsset (80 strands on 3D scalp dome, GuideType=Generated, visible Cards LOD with
	//    GlobalInterpolation=Enable) crushed by CurveDecimation=0.0005 + real UGroomBindingAsset ->
	//    UE 5.9's FGroomBindingBuilder produces only 1 sim guide & 3 coplanar RBF samples (0 cm thickness!).
	//    Audit fails both codes; AutoFix restores decimation & synchronously rebuilds Binding -> PASS!
	{
		TStrongObjectPtr<UGroomAsset> GroomAsset(ADOGroomTestHelpers::BuildCollapsedCardGroomAsset(TEXT("ADO_TestCollapsedCardGroom"), 12.0f));
		TStrongObjectPtr<UGroomBindingAsset> BindingAsset(ADOGroomTestHelpers::BuildRealGroomBinding(TEXT("ADO_TestCollapsedCardBinding"), GroomAsset.Get(), ScalpMesh.Get()));

		AActor* Host = World->SpawnActor<AActor>();
		UGroomComponent* GroomComp = NewObject<UGroomComponent>(Host, TEXT("CollapsedCardGroomComp"));
		GroomComp->SetGroomAsset(GroomAsset.Get(), BindingAsset.Get());
		Host->SetRootComponent(GroomComp);
		GroomComp->RegisterComponent();

		const ADO_NS::FGroomBindingAuditReport BeforeRep = ADO_NS::AuditGroomCardBindingAndRbfHealth(GroomComp);
		TestFalse(TEXT("Collapsed Medium Card Groom fails audit before AutoFix"), BeforeRep.bPassed);
		TestTrue(TEXT("Before audit reports GROOM_GENERATED_GUIDES_COLLAPSED_BY_DECIMATION"),
			BeforeRep.FailureCodes.Contains(TEXT("GROOM_GENERATED_GUIDES_COLLAPSED_BY_DECIMATION")));
		TestTrue(FString::Printf(TEXT("Before audit reports GROOM_RBF_INSUFFICIENT_OR_COPLANAR_SAMPLES (%s)"), *BeforeRep.SummaryLog),
			BeforeRep.FailureCodes.Contains(TEXT("GROOM_RBF_INSUFFICIENT_OR_COPLANAR_SAMPLES")));
		TestEqual(TEXT("AffectedGroupCount == 1"), BeforeRep.AffectedGroupCount, 1);

		const ADO_NS::FGroomBindingAutoFixReport FixRep = ADO_NS::AutoFixMetaHumanMediumGroomCardBinding(
			GroomComp, true, true, /*bRebuildBindingSynchronously=*/true, false);
		TestTrue(FString::Printf(TEXT("AutoFix succeeds via Path 1 decimation restoration + binding rebuild (%s)"), *FixRep.SummaryLog), FixRep.bSuccess);
		TestEqual(TEXT("FixedGroupCount == 1"), FixRep.FixedGroupCount, 1);
		TestTrue(TEXT("BindingAsset rebuilt synchronously"), FixRep.bRebuiltBinding);
		TestTrue(TEXT("Sim guides restored >= 4 after AutoFix"), FixRep.AfterMinSimGuides >= 4);
		TestTrue(TEXT("RBF samples restored >= 4 after AutoFix"), FixRep.AfterMinRbfSamples >= 4);
		TestFalse(TEXT("Path 1 did not need RBF disable fallback"), FixRep.bDisabledGlobalInterpFallback);

		const ADO_NS::FGroomBindingAuditReport AfterRep = ADO_NS::AuditGroomCardBindingAndRbfHealth(GroomComp);
		TestTrue(FString::Printf(TEXT("Re-audit PASSES after AutoFix (%s)"), *AfterRep.SummaryLog), AfterRep.bPassed);
	}

	// 4. Path 2: Stripped GroomAsset (CanRebuildFromDescription() == false) + real degenerate 3-sample RBF UGroomBindingAsset ->
	//    fails GROOM_RBF_INSUFFICIENT_OR_COPLANAR_SAMPLES, AutoFix disables GlobalInterpolation on Card LOD -> PASS!
	{
		TStrongObjectPtr<UGroomAsset> SourceForBinding(ADOGroomTestHelpers::BuildCollapsedCardGroomAsset(TEXT("ADO_TestStrippedSourceGroom"), 12.0f));
		TStrongObjectPtr<UGroomBindingAsset> DegenerateBinding(ADOGroomTestHelpers::BuildRealGroomBinding(TEXT("ADO_TestDegenerateBinding"), SourceForBinding.Get(), ScalpMesh.Get()));

		// Fresh GroomAsset without CommitHairDescription -> CanRebuildFromDescription() is naturally false
		TStrongObjectPtr<UGroomAsset> StrippedGroom(NewObject<UGroomAsset>(
			GetTransientPackage(),
			MakeUniqueObjectName(GetTransientPackage(), UGroomAsset::StaticClass(), TEXT("ADO_TestStrippedCardGroom")),
			RF_Transient));
		StrippedGroom->SetNumGroup(1, true, true);
		StrippedGroom->SetEnableGlobalInterpolation(true);
		StrippedGroom->GetHairGroupsInterpolation()[0].InterpolationSettings.GuideType = EGroomGuideType::Imported;
		{
			FHairGroupsLOD& GL = StrippedGroom->GetHairGroupsLOD()[0];
			GL.LODs.Reset();
			FHairLODSettings CardLod;
			CardLod.bVisible = true;
			CardLod.GeometryType = EGroomGeometryType::Cards;
			CardLod.GlobalInterpolation = EGroomOverrideType::Auto;
			GL.LODs.Add(CardLod);
			// Populate a baked Card LOD entry (and deliberately do NOT call UpdateCachedSettings() beforehand!)
			// to verify Path 2 neither crashes on empty CachedHairGroupsLOD nor wipes baked Cards.LODs!
			StrippedGroom->GetHairGroupsPlatformData()[0].Cards.LODs.AddDefaulted();
		}
		TestFalse(TEXT("StrippedGroom reports CanRebuildFromDescription() == false"), StrippedGroom->CanRebuildFromDescription());

		// Point the already-built 3-sample degenerate binding at StrippedGroom (preserves built SimRootBulkDatas!)
		DegenerateBinding->SetGroom(StrippedGroom.Get());

		AActor* Host2 = World->SpawnActor<AActor>();
		UGroomComponent* GroomComp2 = NewObject<UGroomComponent>(Host2, TEXT("StrippedCardGroomComp"));
		GroomComp2->GroomAsset = StrippedGroom.Get();
		GroomComp2->BindingAsset = DegenerateBinding.Get();
		Host2->SetRootComponent(GroomComp2);
		GroomComp2->RegisterComponent();

		const ADO_NS::FGroomBindingAuditReport BeforeDeg = ADO_NS::AuditGroomCardBindingAndRbfHealth(GroomComp2);
		TestFalse(TEXT("Degenerate 3-sample RBF binding fails audit"), BeforeDeg.bPassed);
		TestTrue(FString::Printf(TEXT("Degenerate binding emits GROOM_RBF_INSUFFICIENT_OR_COPLANAR_SAMPLES (%s)"), *BeforeDeg.SummaryLog),
			BeforeDeg.FailureCodes.Contains(TEXT("GROOM_RBF_INSUFFICIENT_OR_COPLANAR_SAMPLES")));

		// Pass default bRebuildBindingSynchronously=true to verify Path 2 never wipes DegenerateBinding or baked Cards.LODs on stripped grooms
		const ADO_NS::FGroomBindingAutoFixReport FixDeg = ADO_NS::AutoFixMetaHumanMediumGroomCardBinding(
			GroomComp2, true, true, true, false);
		TestTrue(FString::Printf(TEXT("AutoFix Path 2 fallback succeeds when HairDescription is stripped (%s)"), *FixDeg.SummaryLog), FixDeg.bSuccess);
		TestTrue(TEXT("AutoFix Path 2 flagged bDisabledGlobalInterpFallback"), FixDeg.bDisabledGlobalInterpFallback);
		TestFalse(TEXT("AutoFix Path 2 did NOT call BindingAsset->Build() on stripped groom"), FixDeg.bRebuiltBinding);
		TestTrue(TEXT("Stripped groom's DegenerateBinding remains valid (not wiped by Build()->Reset())"), DegenerateBinding->IsValid());
		TestEqual(TEXT("Stripped groom's baked Cards.LODs preserved intact by Path 2"),
			StrippedGroom->GetHairGroupsPlatformData()[0].Cards.LODs.Num(), 1);
		TestEqual(TEXT("Card LOD GlobalInterpolation set to Disable"),
			StrippedGroom->GetHairGroupsLOD()[0].LODs[0].GlobalInterpolation,
			EGroomOverrideType::Disable);

		const ADO_NS::FGroomBindingAuditReport AfterDeg = ADO_NS::AuditGroomCardBindingAndRbfHealth(GroomComp2);
		TestTrue(FString::Printf(TEXT("Re-audit PASSES after Path 2 RBF disable (%s)"), *AfterDeg.SummaryLog), AfterDeg.bPassed);
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FADOGroomWave2SkullStrapRimAndFourAngleStripTest,
	"AgentDataOptics.Wave2.GroomSkullStrapRimAndFourAngleStrip",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FADOGroomWave2SkullStrapRimAndFourAngleStripTest::RunTest(const FString& Parameters)
{
	FPreviewScene::ConstructionValues CV;
	CV.SetTransactional(false);
	CV.SetCreatePhysicsScene(false);
	FPreviewScene Scene(CV);
	UWorld* World = Scene.GetWorld();
	if (!TestNotNull(TEXT("Wave2 Groom preview world valid"), World))
	{
		return false;
	}

	// 1. Build a closed watertight 3D cranium sphere USkeletalMesh (Radius = 11.0 cm centered at origin)
	TStrongObjectPtr<USkeleton> Skel(NewObject<USkeleton>(
		GetTransientPackage(),
		MakeUniqueObjectName(GetTransientPackage(), USkeleton::StaticClass(), TEXT("ADO_W2_SkullSkel")),
		RF_Transient));
	{
		FReferenceSkeletonModifier Mod(Skel.Get());
		Mod.Add(FMeshBoneInfo(TEXT("root"), TEXT("root"), INDEX_NONE), FTransform::Identity);
		Mod.Add(FMeshBoneInfo(TEXT("head"), TEXT("head"), 0), FTransform::Identity);
	}

	TStrongObjectPtr<USkeletalMesh> ClosedSkull(NewObject<USkeletalMesh>(
		GetTransientPackage(),
		MakeUniqueObjectName(GetTransientPackage(), USkeletalMesh::StaticClass(), TEXT("ADO_W2_ClosedSkullMesh")),
		RF_Transient));
	ClosedSkull->SetSkeleton(Skel.Get());
	ClosedSkull->GetRefSkeleton() = Skel->GetReferenceSkeleton();
	ClosedSkull->CalculateInvRefMatrices();
	ClosedSkull->GetMaterials().Add(FSkeletalMaterial(UMaterial::GetDefaultMaterial(MD_Surface), true, false, TEXT("SkullMat"), TEXT("SkullMat")));
	FSkeletalMeshLODInfo& SkullLod = ClosedSkull->AddLODInfo();
	SkullLod.bAllowCPUAccess = true;
	SkullLod.BuildSettings.bRecomputeNormals = true;
	SkullLod.BuildSettings.bRecomputeTangents = true;
	SkullLod.ReductionSettings.NumOfTrianglesPercentage = 1.0f;
	SkullLod.ReductionSettings.NumOfVertPercentage = 1.0f;
	if (FSkeletalMeshModel* Imp = ClosedSkull->GetImportedModel(); Imp && Imp->LODModels.Num() == 0)
	{
		Imp->LODModels.Add(new FSkeletalMeshLODModel());
	}
	{
		FMeshDescription MD;
		FSkeletalMeshAttributes Attrs(MD);
		Attrs.Register();
		const FReferenceSkeleton& Ref = ClosedSkull->GetRefSkeleton();
		auto BNames = Attrs.GetBoneNames();
		auto BParents = Attrs.GetBoneParentIndices();
		auto BPoses = Attrs.GetBonePoses();
		for (int32 b = 0; b < Ref.GetRawBoneNum(); ++b)
		{
			const FBoneID BID = Attrs.CreateBone();
			BNames[BID] = Ref.GetBoneName(b);
			BParents[BID] = Ref.GetRawParentIndex(b);
			BPoses[BID] = Ref.GetRawRefBonePose()[b];
		}
		const FPolygonGroupID PG = MD.CreatePolygonGroup();
		Attrs.GetPolygonGroupMaterialSlotNames()[PG] = TEXT("SkullMat");
		auto VPos = MD.GetVertexPositions();
		auto VSW = Attrs.GetVertexSkinWeights();
		auto IUV = Attrs.GetVertexInstanceUVs();
		IUV.SetNumChannels(1);
		const UE::AnimationCore::FBoneWeights HeadW = UE::AnimationCore::FBoneWeights::Create({ UE::AnimationCore::FBoneWeight(1, 1.0f) });

		constexpr float SkullR = 11.0f;
		constexpr int32 Rings = 12, Segs = 20;
		const FVertexID SouthPole = MD.CreateVertex();
		VPos[SouthPole] = FVector3f(0.0f, 0.0f, -SkullR);
		VSW.Set(SouthPole, HeadW);
		const FVertexID NorthPole = MD.CreateVertex();
		VPos[NorthPole] = FVector3f(0.0f, 0.0f, SkullR);
		VSW.Set(NorthPole, HeadW);

		TArray<FVertexID> RingGrid;
		RingGrid.SetNum((Rings - 1) * Segs);
		for (int32 r = 1; r < Rings; ++r)
		{
			const float Phi = -HALF_PI + (PI * static_cast<float>(r)) / static_cast<float>(Rings);
			const float CosP = FMath::Cos(Phi), SinP = FMath::Sin(Phi);
			for (int32 s = 0; s < Segs; ++s)
			{
				const float Az = (2.0f * PI * static_cast<float>(s)) / static_cast<float>(Segs);
				const FVertexID V = MD.CreateVertex();
				VPos[V] = FVector3f(SkullR * CosP * FMath::Cos(Az), SkullR * CosP * FMath::Sin(Az), SkullR * SinP);
				VSW.Set(V, HeadW);
				RingGrid[(r - 1) * Segs + s] = V;
			}
		}
		auto MkI = [&](FVertexID V)
		{
			const FVertexInstanceID I = MD.CreateVertexInstance(V);
			IUV.Set(I, 0, FVector2f(0.5f, 0.5f));
			return I;
		};
		for (int32 s = 0; s < Segs; ++s)
		{
			const int32 ns = (s + 1) % Segs;
			// Outward UE left-handed winding
			MD.CreateTriangle(PG, { MkI(SouthPole), MkI(RingGrid[ns]), MkI(RingGrid[s]) });
			MD.CreateTriangle(PG, { MkI(NorthPole), MkI(RingGrid[(Rings - 2) * Segs + s]), MkI(RingGrid[(Rings - 2) * Segs + ns]) });
		}
		for (int32 r = 0; r < Rings - 2; ++r)
		{
			for (int32 s = 0; s < Segs; ++s)
			{
				const int32 ns = (s + 1) % Segs;
				const FVertexID A = RingGrid[r * Segs + s], B = RingGrid[r * Segs + ns];
				const FVertexID C = RingGrid[(r + 1) * Segs + ns], D = RingGrid[(r + 1) * Segs + s];
				MD.CreateTriangle(PG, { MkI(A), MkI(C), MkI(B) });
				MD.CreateTriangle(PG, { MkI(A), MkI(D), MkI(C) });
			}
		}
		ClosedSkull->CreateMeshDescription(0, MoveTemp(MD));
		ClosedSkull->CommitMeshDescription(0);
		ClosedSkull->Build();
		FAssetCompilingManager::Get().FinishAllCompilation();
	}

	// 2. Build a UStaticMesh helmet with a primary upper dome (Z in [1..14], R = 13.5 cm) PLUS a disconnected lower cheek chinstrap box (X in [11.5..12.8], Y in [-2..+2], Z in [-6..0])
	TStrongObjectPtr<UStaticMesh> HelmetSM(NewObject<UStaticMesh>(
		GetTransientPackage(),
		MakeUniqueObjectName(GetTransientPackage(), UStaticMesh::StaticClass(), TEXT("ADO_W2_HelmetWithStrap")),
		RF_Transient));
	HelmetSM->bAllowCPUAccess = true;
	HelmetSM->SetNumSourceModels(1);
	HelmetSM->GetStaticMaterials().Add(FStaticMaterial(UMaterial::GetDefaultMaterial(MD_Surface), TEXT("HelmetMat")));
	{
		FMeshDescription* MD = HelmetSM->CreateMeshDescription(0);
		FStaticMeshAttributes SMA(*MD);
		SMA.Register();
		const FPolygonGroupID PG = MD->CreatePolygonGroup();
		SMA.GetPolygonGroupMaterialSlotNames()[PG] = TEXT("HelmetMat");
		auto VPos = MD->GetVertexPositions();
		auto IUV = SMA.GetVertexInstanceUVs();
		IUV.SetNumChannels(1);
		auto Mk = [&](FVertexID V)
		{
			const FVertexInstanceID I = MD->CreateVertexInstance(V);
			IUV.Set(I, 0, FVector2f(0.5f, 0.5f));
			return I;
		};

		// Primary watertight helmet shell (sphere cap Z >= 0 closed at Z=1.0 bottom disk, R = 13.5 cm)
		constexpr float HelmR = 13.5f;
		constexpr int32 HRings = 7, HSegs = 20;
		const FVertexID TopPole = MD->CreateVertex();
		VPos[TopPole] = FVector3f(0.0f, 0.0f, HelmR);
		const FVertexID BotDiskCenter = MD->CreateVertex();
		VPos[BotDiskCenter] = FVector3f(0.0f, 0.0f, 1.0f);

		TArray<FVertexID> HGrid;
		HGrid.SetNum(HRings * HSegs);
		for (int32 r = 0; r < HRings; ++r)
		{
			const float Phi = FMath::Lerp(0.08f, 1.42f, static_cast<float>(r) / static_cast<float>(HRings - 1));
			for (int32 s = 0; s < HSegs; ++s)
			{
				const float Az = (2.0f * PI * static_cast<float>(s)) / static_cast<float>(HSegs);
				const FVertexID V = MD->CreateVertex();
				VPos[V] = FVector3f(HelmR * FMath::Cos(Phi) * FMath::Cos(Az), HelmR * FMath::Cos(Phi) * FMath::Sin(Az), HelmR * FMath::Sin(Phi));
				HGrid[r * HSegs + s] = V;
			}
		}
		for (int32 s = 0; s < HSegs; ++s)
		{
			const int32 ns = (s + 1) % HSegs;
			MD->CreateTriangle(PG, { Mk(BotDiskCenter), Mk(HGrid[s]), Mk(HGrid[ns]) });
			MD->CreateTriangle(PG, { Mk(TopPole), Mk(HGrid[(HRings - 1) * HSegs + ns]), Mk(HGrid[(HRings - 1) * HSegs + s]) });
		}
		for (int32 r = 0; r < HRings - 1; ++r)
		{
			for (int32 s = 0; s < HSegs; ++s)
			{
				const int32 ns = (s + 1) % HSegs;
				MD->CreateTriangle(PG, { Mk(HGrid[r * HSegs + s]), Mk(HGrid[(r + 1) * HSegs + ns]), Mk(HGrid[r * HSegs + ns]) });
				MD->CreateTriangle(PG, { Mk(HGrid[r * HSegs + s]), Mk(HGrid[(r + 1) * HSegs + s]), Mk(HGrid[(r + 1) * HSegs + ns]) });
			}
		}

		// Disconnected lower cheek chinstrap box: X in [11.4, 13.0], Y in [-1.8, 1.8], Z in [-6.5, -0.5]
		const FVector3f SMin(11.4f, -1.8f, -6.5f), SMax(13.0f, 1.8f, -0.5f);
		const FVector3f SC[8] = {
			{ SMin.X, SMin.Y, SMin.Z }, { SMax.X, SMin.Y, SMin.Z }, { SMax.X, SMax.Y, SMin.Z }, { SMin.X, SMax.Y, SMin.Z },
			{ SMin.X, SMin.Y, SMax.Z }, { SMax.X, SMin.Y, SMax.Z }, { SMax.X, SMax.Y, SMax.Z }, { SMin.X, SMax.Y, SMax.Z }
		};
		FVertexID SV[8];
		for (int32 i = 0; i < 8; ++i) { SV[i] = MD->CreateVertex(); VPos[SV[i]] = SC[i]; }
		const int32 SQuads[6][4] = { { 3, 2, 6, 7 }, { 1, 0, 4, 5 }, { 2, 1, 5, 6 }, { 0, 3, 7, 4 }, { 7, 6, 5, 4 }, { 0, 1, 2, 3 } };
		for (int32 q = 0; q < 6; ++q)
		{
			MD->CreateTriangle(PG, { Mk(SV[SQuads[q][0]]), Mk(SV[SQuads[q][1]]), Mk(SV[SQuads[q][2]]) });
			MD->CreateTriangle(PG, { Mk(SV[SQuads[q][0]]), Mk(SV[SQuads[q][2]]), Mk(SV[SQuads[q][3]]) });
		}
		HelmetSM->CommitMeshDescription(0);
		HelmetSM->Build(true);
		FAssetCompilingManager::Get().FinishAllCompilation();
	}

	// 3. Build a UGroomAsset (Strands LOD0) containing:
	//    - Clean crown strands (s = 0..31)
	//    - 4 strands penetrating inward into closed cranium (R = 9.6 cm < 11.0 cm -> 14 mm inward penetration!)
	//    - 4 cheek strands slicing through the disconnected chinstrap box at X=12.2, Y=0, Z=-5..+1
	//    - 4 rim-shelf kink strands making a 90+ deg horizontal shelf jag right at the Z=1.0 helmet rim!
	TStrongObjectPtr<UGroomAsset> DefectGroom(NewObject<UGroomAsset>(
		GetTransientPackage(),
		MakeUniqueObjectName(GetTransientPackage(), UGroomAsset::StaticClass(), TEXT("ADO_W2_SkullStrapKinkGroom")),
		RF_Transient));
	{
		FHairDescription HairDesc;
		auto AppendStrand = [&](const TArray<FVector3f>& Pts)
		{
			const FStrandID SID = HairDesc.AddStrand();
			SetHairStrandAttribute(HairDesc, SID, HairAttribute::Strand::VertexCount, Pts.Num());
			SetHairStrandAttribute(HairDesc, SID, HairAttribute::Strand::GroupID, 0);
			SetHairStrandAttribute(HairDesc, SID, HairAttribute::Strand::Guide, 0);
			for (const FVector3f& P : Pts)
			{
				const FVertexID VID = HairDesc.AddVertex();
				SetHairVertexAttribute(HairDesc, VID, HairAttribute::Vertex::Position, P);
			}
		};

		// 32 clean strands tucked under helmet dome (skimming outside R=11.0 cm skull at R=11.35..11.55 cm, inside R=13.5 cm dome)
		for (int32 s = 0; s < 32; ++s)
		{
			const float Az = (2.0f * PI * static_cast<float>(s)) / 32.0f;
			const FVector3f Horiz(FMath::Cos(Az), FMath::Sin(Az), 0.0f);
			auto SphericalPt = [&](float R, float PhiRad) -> FVector3f
			{
				return Horiz * (R * FMath::Cos(PhiRad)) + FVector3f(0.0f, 0.0f, R * FMath::Sin(PhiRad));
			};
			AppendStrand({
				SphericalPt(11.20f, 0.52f),
				SphericalPt(11.40f, 0.40f),
				SphericalPt(11.45f, 0.28f),
				SphericalPt(11.50f, 0.16f)
			});
		}
		// 4 cranium-penetrating strands (root on scalp R=11.1, middle vertices dive inside closed skull R=9.4!)
		for (int32 k = 0; k < 4; ++k)
		{
			const float YOff = -0.6f + 0.4f * k;
			AppendStrand({
				FVector3f(-11.1f, YOff, 2.0f),
				FVector3f(-9.4f, YOff, 1.0f),
				FVector3f(-9.3f, YOff, -0.5f),
				FVector3f(-11.3f, YOff, -2.0f)
			});
		}
		// 4 chinstrap-interpenetrating cheek strands slicing right through [11.4..13.0] x [-1.8..1.8] x [-6.5..-0.5]
		for (int32 k = 0; k < 4; ++k)
		{
			const float YOff = -0.9f + 0.6f * k;
			AppendStrand({
				FVector3f(11.15f, YOff, 1.5f),
				FVector3f(12.20f, YOff, -1.5f),
				FVector3f(12.25f, YOff, -3.5f),
				FVector3f(12.20f, YOff, -5.5f)
			});
		}
		// 4 rim-shelf kink strands (> 90 deg sharp horizontal Z-shelf jag right at the Z=1.0 helmet rim between smooth segments)
		for (int32 k = 0; k < 4; ++k)
		{
			const float XOff = -1.2f + 0.8f * k;
			AppendStrand({
				FVector3f(XOff, 11.15f, 5.2f),
				FVector3f(XOff, 11.20f, 3.2f),
				FVector3f(XOff, 11.25f, 1.2f),   // smooth vertical drop down to rim Z=1.2
				FVector3f(XOff, 13.85f, 1.2f),   // 90-deg horizontal shelf outward at rim!
				FVector3f(XOff, 13.90f, -1.5f),  // 90-deg drop downward outside rim!
				FVector3f(XOff, 13.95f, -4.0f)   // smooth continuation below rim
			});
		}

		DefectGroom->CommitHairDescription(MoveTemp(HairDesc), EHairDescriptionType::Source);
		DefectGroom->SetNumGroup(1, true, true);
		DefectGroom->SetEnableGlobalInterpolation(false);
		DefectGroom->CacheDerivedDatas();
	}

	AActor* Host = World->SpawnActor<AActor>();
	USkeletalMeshComponent* HeadComp = NewObject<USkeletalMeshComponent>(Host, TEXT("HeadSkullComp"));
	HeadComp->SetSkeletalMesh(ClosedSkull.Get());
	Host->SetRootComponent(HeadComp);
	HeadComp->RegisterComponent();

	UStaticMeshComponent* HelmetComp = NewObject<UStaticMeshComponent>(Host, TEXT("HelmetWithStrapComp"));
	HelmetComp->SetStaticMesh(HelmetSM.Get());
	HelmetComp->SetupAttachment(HeadComp);
	HelmetComp->RegisterComponent();

	UGroomComponent* GroomComp = NewObject<UGroomComponent>(Host, TEXT("Wave2DefectGroomComp"));
	GroomComp->SetGroomAsset(DefectGroom.Get());
	GroomComp->SetupAttachment(HeadComp);
	GroomComp->RegisterComponent();

	const FString StripPng = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("ADO_Wave2_VisualProof/groom_4angle_defects.png"));
	const ADO_NS::FGroomValidationReport Rep = ADO_NS::InspectGroomDataOptics(GroomComp, HelmetComp, 256, StripPng);

	TestFalse(FString::Printf(TEXT("Wave2 Groom defects fail validation (%s)"), *Rep.SummaryLog), Rep.bPassed);
	TestTrue(FString::Printf(TEXT("Detects interior cranium penetration (count=%d, max=%.1fmm)"),
		Rep.InteriorSkullPenetratingPointCount, Rep.MaxInteriorSkullPenetrationMm),
		Rep.InteriorSkullPenetratingPointCount >= 1 &&
		Rep.FailureCodes.Contains(TEXT("GROOM_INTERIOR_SKULL_OR_EAR_PENETRATION")));
	TestTrue(FString::Printf(TEXT("Detects secondary chinstrap interpenetration (count=%d)"),
		Rep.HeadgearStrapPenetratingPointCount),
		Rep.HeadgearStrapPenetratingPointCount >= 1 &&
		Rep.FailureCodes.Contains(TEXT("GROOM_HEADGEAR_STRAP_INTERPENETRATION")));
	TestTrue(FString::Printf(TEXT("Detects >78-deg helmet rim shelf kink (count=%d)"),
		Rep.RimShelfKinkStrandCount),
		Rep.RimShelfKinkStrandCount >= 1 &&
		Rep.FailureCodes.Contains(TEXT("GROOM_RIM_SHELF_KINK")));
	TestTrue(TEXT("4-angle defect-highlighted Groom diagnostic strip PNG written to disk"),
		!Rep.DiagnosticStripPngPath.IsEmpty() && IFileManager::Get().FileExists(*Rep.DiagnosticStripPngPath));

	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS

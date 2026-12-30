// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// -NullRHI calibration tests for lenses that step a real Play world, and for raw cloth depth. The shapes are plain spheres.
//  1. ADO_ExtremePoseOptics: cloth simulation points inside the body, before a GPU clean-up pass can hide them.
//  2. ADO_OpticsShared: whole-game stepping, on a throwaway game world.
//  3. ADO_PerfOptics: the RHI thread lengthens the next Play step.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "ADO/ADO_ExtremePoseOptics.h"
#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_PerfOptics.h"

#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/WorldSettings.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAgentDataOpticsWave12PlayOpticsTest,
	"AgentDataOptics.Wave12.PlayOptics",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAgentDataOpticsWave12PlayOpticsTest::RunTest(const FString& Parameters)
{
#if ADO_WITH_EXTREME_POSE_OPTICS
	{
		// A 10 cm sphere whose vertices are split along one meridian, as at a UV seam. bOpen leaves off the top cap, like a neck.
		auto BuildBody = [](bool bOpen, bool bFlip)
		{
			ADO_NS::FActualGpuMeshReadbackData M;
			constexpr int32 Rings = 24, Segs = 48;
			for (int32 r = 0; r <= Rings; ++r)
			{
				for (int32 s = 0; s <= Segs; ++s)
				{
					const double Theta = UE_DOUBLE_PI * r / Rings, Phi = 2.0 * UE_DOUBLE_PI * s / Segs;
					M.WorldPositions.Add(10.0 * FVector(FMath::Sin(Theta) * FMath::Cos(Phi), FMath::Sin(Theta) * FMath::Sin(Phi), FMath::Cos(Theta)));
				}
			}
			for (int32 r = bOpen ? 2 : 0; r < Rings; ++r)
			{
				for (int32 s = 0; s < Segs; ++s)
				{
					const uint32 A = r * (Segs + 1) + s, B = A + 1, C = A + Segs + 1, D = C + 1;
					if (bFlip) M.Indices.Append({ A, B, C, B, D, C });
					else M.Indices.Append({ A, C, B, B, C, D });
				}
			}
			return M;
		};
		const TArray<FVector> Points = { FVector(9.5, 0, 0), FVector(0, -8, 0), FVector(10.5, 0, 0), FVector(0, 0, -9.95), FVector(0, 0, 14) };
		for (const bool bFlip : { false, true })
		{
			const ADO_NS::FRawClothDepthResult R = ADO_NS::EvaluateRawClothInsideBody(BuildBody(true, bFlip), Points);
			TestTrue(TEXT("1a Evaluated"), R.bEvaluated && R.FreePointCount == 5);
			TestEqual(TEXT("1a Only points more than 1 mm inside count, whichever way the triangles wind"), R.InsidePointCount, 2);
			TestTrue(FString::Printf(TEXT("1a Deepest is 20 mm (%.2f)"), R.DeepestMm), FMath::IsNearlyEqual(R.DeepestMm, 20.0f, 0.6f));
			TestTrue(TEXT("1a Deepest point located"), R.DeepestLocationCm.Equals(Points[1]));
		}

		TBitArray<> Free(true, Points.Num());
		Free[1] = false;
		ADO_NS::FActualGpuMeshReadbackData Drawn;
		Drawn.WorldPositions = { FVector(10.2, 0, 0), FVector(0, 9.6, 0) };
		const ADO_NS::FRawClothDepthResult Masked = ADO_NS::EvaluateRawClothInsideBody(BuildBody(false, false), Points, &Free, &Drawn);
		TestTrue(TEXT("1b Pinned points are left out"), Masked.FreePointCount == 4 && Masked.InsidePointCount == 1);
		TestTrue(TEXT("1b The drawn garment is measured separately"),
			Masked.RenderedInsideVertexCount == 1 && FMath::IsNearlyEqual(Masked.RenderedDeepestMm, 4.0f, 0.6f));

		Free.Init(false, Points.Num());
		const ADO_NS::FRawClothDepthResult Pinned = ADO_NS::EvaluateRawClothInsideBody(BuildBody(false, false), Points, &Free);
		TestTrue(TEXT("1c Fully pinned cloth is reported as not evaluated"), !Pinned.bEvaluated && !Pinned.Note.IsEmpty());
		TestFalse(TEXT("1c So is an unreadable body"), ADO_NS::EvaluateRawClothInsideBody(ADO_NS::FActualGpuMeshReadbackData(), Points).bEvaluated);

		const FString Code(TEXT("CLOTH_SOLVER_INSIDE_BODY"));
		ADO_NS::FExtremePoseOpticsConfig Cfg;
		TArray<ADO_NS::FExtremePoseCheckpointSample> Cps;
		Cps.SetNum(4);
		for (int32 i = 0; i < Cps.Num(); ++i)
		{
			Cps[i].TimeSec = 0.5f * i;
			Cps[i].RawDepth.bEvaluated = true;
			Cps[i].RawDepth.FreePointCount = 1000;
			Cps[i].RawDepth.InsidePct = (i == 1) ? 6.0f : 0.2f;
			Cps[i].RawDepth.DeepestMm = (i == 1) ? 12.0f : 1.5f;
		}
		TestFalse(TEXT("1d One bad checkpoint is a transient"),
			ADO_NS::EvaluateExtremePoseFromCheckpoints(Cps, 92.0f, 18.0f, true, Cfg).FailureCodes.Contains(Code));
		Cps[2].RawDepth.InsidePct = 5.0f;
		const ADO_NS::FExtremePoseOpticsReport Held = ADO_NS::EvaluateExtremePoseFromCheckpoints(Cps, 92.0f, 18.0f, true, Cfg);
		TestTrue(TEXT("1e Held over two checkpoints fails"), Held.FailureCodes.Contains(Code));
		TestTrue(TEXT("1e Level, depth and checkpoint reported"), FMath::IsNearlyEqual(Held.SustainedRawInsidePct, 5.0f, 0.01f) &&
			FMath::IsNearlyEqual(Held.PeakRawInsideDepthMm, 12.0f, 0.01f) && Held.DeepestRawCheckpoint == 1);
		Cfg.MaxAllowedRawInsidePct = 0.0f;
		TestFalse(TEXT("1f A limit of 0 reports without gating"),
			ADO_NS::EvaluateExtremePoseFromCheckpoints(Cps, 92.0f, 18.0f, true, Cfg).FailureCodes.Contains(Code));
	}
#endif

	{
		bool bPassed = true;
		FString Code(TEXT("NONE"));
		TArray<FString> Codes;
		ADO_NS::FPlayStepStats Stats;
		TestTrue(TEXT("2a A clean run keeps its verdict"), !ADO_NS::ApplyPlayStepVerdict(Stats, bPassed, Code, Codes) && bPassed);
		Stats.MotionMismatchFrameCount = 3;
		TestTrue(TEXT("2b A replaced motion fails"), ADO_NS::ApplyPlayStepVerdict(Stats, bPassed, Code, Codes) && !bPassed && Code == TEXT("PLAY_MOTION_OVERRIDDEN"));
		Stats.bStoppedEarly = true;
		ADO_NS::ApplyPlayStepVerdict(Stats, bPassed, Code, Codes);
		TestEqual(TEXT("2c An early stop outranks it"), Code, FString(TEXT("PLAY_STOPPED_EARLY")));

		USkeletalMesh* Cube = LoadObject<USkeletalMesh>(nullptr, TEXT("/Engine/EngineMeshes/SkeletalCube.SkeletalCube"));
		UWorld* World = UWorld::CreateWorld(EWorldType::Game, /*bInformEngineOfWorld=*/false);
		if (!TestNotNull(TEXT("Test mesh"), Cube) || !TestNotNull(TEXT("Test world"), World)) return false;
		GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
		World->InitializeActorsForPlay(FURL());

		AActor* Actor = World->SpawnActor<AActor>();
		auto AddMesh = [&](const TCHAR* Name)
		{
			USkeletalMeshComponent* C = NewObject<USkeletalMeshComponent>(Actor, Name);
			C->SetSkeletalMeshAsset(Cube);
			C->RegisterComponentWithWorld(World);
			return C;
		};
		USkeletalMeshComponent* Body = AddMesh(TEXT("Body"));
		USkeletalMeshComponent* Garment = AddMesh(TEXT("Garment"));
		{
			ADO_NS::FScopedPlayStepper Early;
			TestTrue(TEXT("2d A world that has not begun play is refused, with a note"), !Early.Begin(World, Body, Garment) && !Early.GetStats().Note.IsEmpty());
			World->GetWorldSettings()->NotifyBeginPlay();

			ADO_NS::FScopedPlayStepper Stepper;
			TestTrue(TEXT("2e A playing world is accepted"), Stepper.Begin(World, Body, Garment));
			const double Start = World->GetTimeSeconds();
			for (int32 i = 0; i < 3; ++i) Stepper.StepFrame(0.02f);
			TestTrue(TEXT("2e The whole world advanced by the requested steps"), FMath::IsNearlyEqual(World->GetTimeSeconds() - Start, 0.06, 1.0e-4));
			TestFalse(TEXT("2e A mesh without cloth is not reported as simulating"), Stepper.IsGarmentSimulating());
			World->GetWorldSettings()->SetTimeDilation(0.5f);
			Stepper.StepFrame(0.02f);
			TestTrue(TEXT("2f Slow motion does not change the step"), FMath::IsNearlyEqual(World->GetTimeSeconds() - Start, 0.08, 1.0e-4));
			TestTrue(TEXT("2g Frames counted, nothing overridden"), Stepper.GetStats().FrameCount == 4 && Stepper.GetStats().MotionMismatchFrameCount == 0);
		}
		World->EndPlay(EEndPlayReason::Quit);
		GEngine->DestroyWorldContext(World);
		World->DestroyWorld(/*bInformEngineOfWorld=*/false);
	}

#if ADO_WITH_PERF_OPTICS
	TestEqual(TEXT("3a A slow RHI thread lengthens the step"), ADO_NS::ComputePlayStepSeconds(5.0f, 8.0f, 9.0f, 30.0f), 0.03f, 1.0e-5f);
#endif
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS

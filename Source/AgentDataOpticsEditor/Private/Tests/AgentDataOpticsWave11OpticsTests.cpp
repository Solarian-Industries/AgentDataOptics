// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Analytical -NullRHI calibration tests for Wave 11 ADO upgrades. All shapes are plain sheets and domes: none of these
// measurements knows about body regions.
//  1. ADO_ClothTemporalJitterOptics: slow (~0.5-4 Hz) cloth-vs-skin wobble with body motion subtracted.
//  2. ADO_ExtremePoseOptics: cloth loft above upward-facing skin, with honest bridging over hollows subtracted.
//  3. ADO_PerfOptics: out-of-view cost attribution, and a live off-frustum probe that restores the component.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "ADO/ADO_ClothTemporalJitterOptics.h"
#include "ADO/ADO_ExtremePoseOptics.h"
#include "ADO/ADO_PerfOptics.h"
#include "AgentDataOpticsSubsystem.h"

#include "Components/StaticMeshComponent.h"
#include "Editor.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "PreviewScene.h"

namespace ADOWave11TestInternal
{
	using FSurface = TFunction<FVector(double, double)>;

	/** Builds a (2N+1)^2 sheet over [-HalfCm, HalfCm]^2 with up-facing analytic normals. */
	static ADO_NS::FActualGpuMeshReadbackData BuildSheet(int32 N, double HalfCm, const FSurface& F)
	{
		ADO_NS::FActualGpuMeshReadbackData M;
		const int32 Row = 2 * N + 1;
		for (int32 y = -N; y <= N; ++y)
		{
			for (int32 x = -N; x <= N; ++x)
			{
				const double U = x * HalfCm / N;
				const double V = y * HalfCm / N;
				constexpr double E = 0.01;
				M.WorldPositions.Add(F(U, V));
				M.WorldNormals.Add(FVector::CrossProduct(F(U + E, V) - F(U - E, V), F(U, V + E) - F(U, V - E)).GetSafeNormal());
			}
		}
		for (int32 y = 0; y + 1 < Row; ++y)
		{
			for (int32 x = 0; x + 1 < Row; ++x)
			{
				const uint32 A = static_cast<uint32>(y * Row + x);
				const uint32 R = static_cast<uint32>(Row);
				M.Indices.Append({ A, A + 1, A + R, A + 1, A + R + 1, A + R });
			}
		}
		return M;
	}

#if ADO_WITH_CLOTH_TEMPORAL_JITTER
	struct FWobbleCase
	{
		double NormalAmpMm = 0.0;     // peak-to-peak, in one 8 cm patch
		double TangentialAmpMm = 0.0; // peak-to-peak, in the same patch
		double Hz = 1.5;
		double BuzzMm = 0.0;          // alternates sign every frame
		double DriftMmPerSec = 0.0;
		double BodySwayMm = 3.0;
		double Seconds = 2.2;
		bool bCpuAlsoWobbles = true;
		int32 LoopFrame = INDEX_NONE; // frame where the animation loops
		double LoopJumpMm = 0.0;      // skin jump there; the cloth swings 8 mm while it catches up
		bool bPassLoopMask = true;
	};

	/** Cloth 5 mm off a curved, swaying body sheet. The wobble patch is centred 10 cm along +X. */
	static ADO_NS::FClothLowFreqWobbleStats RunWobble(const FWobbleCase& C)
	{
		TArray<TArray<FVector>> Gpu;
		TArray<TArray<FVector>> Cpu;
		TArray<TArray<FVector>> Body;
		TArray<double> Times;
		TArray<uint32> BodyIndices;
		const int32 Frames = static_cast<int32>(C.Seconds * 45.0);
		for (int32 f = 0; f < Frames; ++f)
		{
			const double T = f / 45.0;
			const double Wave = FMath::Sin(2.0 * UE_DOUBLE_PI * C.Hz * T);
			const double Jump = (C.LoopFrame != INDEX_NONE && f >= C.LoopFrame) ? C.LoopJumpMm / 10.0 : 0.0;
			const FVector Sway(Jump + C.BodySwayMm / 20.0 * FMath::Sin(2.0 * UE_DOUBLE_PI * 0.3 * T), 0.0, 100.0);
			auto Skin = [&](double U, double V) { return Sway + FVector(U, V, -(U * U + V * V) / 80.0); };
			auto Cloth = [&](double U, double V, bool bWobble)
			{
				const double M = (bWobble && (FMath::Square(U - 10.0) + V * V) < 16.0) ? 1.0 : 0.0;
				// Slide along the curved skin, so sliding does not also move the cloth toward or away from it.
				const double SinceLoop = (C.LoopFrame != INDEX_NONE && C.LoopJumpMm > 0.0 && f >= C.LoopFrame) ? (f - C.LoopFrame) / 45.0 : -1.0;
				const double Swing = (SinceLoop >= 0.0) ? 0.8 * FMath::Exp(-SinceLoop * 12.0) * FMath::Cos(2.0 * UE_DOUBLE_PI * 2.0 * SinceLoop) : 0.0;
				const double Slide = C.TangentialAmpMm / 20.0 * Wave * M + C.DriftMmPerSec / 10.0 * T;
				return Skin(U + Slide, V) + FVector(
					0.0, 0.0, 0.5 + Swing + C.NormalAmpMm / 20.0 * Wave * M + C.BuzzMm / 20.0 * ((f & 1) ? 1.0 : -1.0));
			};
			const ADO_NS::FActualGpuMeshReadbackData BodyFrame = BuildSheet(20, 20.0, Skin);
			Body.Add(BodyFrame.WorldPositions);
			BodyIndices = BodyFrame.Indices;
			Gpu.Add(BuildSheet(20, 19.0, [&](double U, double V) { return Cloth(U, V, true); }).WorldPositions);
			Cpu.Add(BuildSheet(20, 19.0, [&](double U, double V) { return Cloth(U, V, C.bCpuAlsoWobbles); }).WorldPositions);
			Times.Add(T);
		}
		TBitArray<> Loops;
		Loops.Init(false, Frames);
		if (Loops.IsValidIndex(C.LoopFrame)) Loops[C.LoopFrame] = true;
		return ADO_NS::EvaluateClothLowFreqWobbleFromFrames(Gpu, &Cpu, Body, BodyIndices, Times,
			ADO_NS::FClothTemporalJitterConfig(), nullptr, nullptr, 0, C.bPassLoopMask ? &Loops : nullptr);
	}
#endif
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAgentDataOpticsWave11OpticsTest,
	"AgentDataOptics.Wave11.SlowWobbleUpwardLoftAndOffFrustumCost",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAgentDataOpticsWave11OpticsTest::RunTest(const FString& Parameters)
{
	using namespace ADOWave11TestInternal;

	// ============================================================================================================
	// 1. Slow cloth-vs-skin wobble
	// ============================================================================================================
#if ADO_WITH_CLOTH_TEMPORAL_JITTER
	{
		const FString NormalCode(TEXT("CLOTH_LOW_FREQ_WOBBLE_NORMAL"));
		const FString TangentialCode(TEXT("CLOTH_LOW_FREQ_WOBBLE_TANGENTIAL"));

		const ADO_NS::FClothLowFreqWobbleStats Still = RunWobble(FWobbleCase());
		TestTrue(TEXT("1a Still cloth on a swaying body is evaluated and gated"), Still.bEvaluated && Still.bGateApplied);
		TestEqual(TEXT("1a Still cloth on a swaying body passes"), Still.FailureCodes.Num(), 0);

		FWobbleCase Normal;
		Normal.NormalAmpMm = 6.0;
		const ADO_NS::FClothLowFreqWobbleStats N = RunWobble(Normal);
		TestTrue(TEXT("1b 6 mm 1.5 Hz patch flags the normal code only"), N.FailureCodes.Contains(NormalCode) && !N.FailureCodes.Contains(TangentialCode));
		TestTrue(FString::Printf(TEXT("1b Measured size is close to 6 mm (%.2f)"), N.WorstNormalWobbleMm), N.WorstNormalWobbleMm > 4.8f && N.WorstNormalWobbleMm < 6.3f);
		TestTrue(TEXT("1b Located at the patch"), FMath::Abs(N.WorstLocationCm.X - 10.0) < 5.0 && FMath::Abs(N.WorstLocationCm.Y) < 5.0);
		TestTrue(TEXT("1b Garment-wide P95 alone would miss it"), N.P95NormalWobbleMm < 2.0f);
		TestEqual(TEXT("1b Attributed to the CPU solver"), N.Source, FString(TEXT("CpuClothSolver")));

		Normal.bCpuAlsoWobbles = false;
		TestEqual(TEXT("1c Attributed to the GPU deformer when CPU cloth is still"), RunWobble(Normal).Source, FString(TEXT("GpuDeformer")));

		FWobbleCase Slide;
		Slide.TangentialAmpMm = 8.0;
		const ADO_NS::FClothLowFreqWobbleStats S = RunWobble(Slide);
		TestTrue(FString::Printf(TEXT("1d Sliding patch flags the tangential code only (normal=%.2f tangential=%.2f)"), S.WorstNormalWobbleMm, S.WorstTangentialWobbleMm),
			S.FailureCodes.Contains(TangentialCode) && !S.FailureCodes.Contains(NormalCode));

		FWobbleCase Buzz;
		Buzz.BuzzMm = 2.0;
		TestEqual(TEXT("1e Frame-to-frame buzz is left to the jitter metrics"), RunWobble(Buzz).FailureCodes.Num(), 0);

		FWobbleCase Drift;
		Drift.DriftMmPerSec = 3.0;
		const ADO_NS::FClothLowFreqWobbleStats D = RunWobble(Drift);
		TestTrue(TEXT("1f One-way settling is reported, not gated"), D.FailureCodes.Num() == 0 && D.P95DriftMm > 3.0f);

		FWobbleCase Walking = Normal;
		Walking.BodySwayMm = 200.0;
		const ADO_NS::FClothLowFreqWobbleStats W = RunWobble(Walking);
		TestTrue(TEXT("1g A moving body is measured but not gated"), W.bEvaluated && !W.bGateApplied && W.FailureCodes.Num() == 0);

		FWobbleCase Short = Normal;
		Short.Seconds = 0.7;
		TestFalse(TEXT("1h Too short a window is reported as not evaluated"), RunWobble(Short).bEvaluated);

		FWobbleCase Jump;
		Jump.LoopFrame = 65;
		Jump.LoopJumpMm = 20.0;
		const ADO_NS::FClothLowFreqWobbleStats J = RunWobble(Jump);
		TestTrue(TEXT("1i Cloth swinging after a loop jump is not idle wobble"), J.bEvaluated && J.FailureCodes.Num() == 0);
		Jump.bPassLoopMask = false;
		TestTrue(TEXT("1i The same swing is wobble when no loop explains it"), RunWobble(Jump).FailureCodes.Contains(NormalCode));

		FWobbleCase Seamless = Normal;
		Seamless.LoopFrame = 49;
		const ADO_NS::FClothLowFreqWobbleStats L = RunWobble(Seamless);
		TestTrue(TEXT("1j A seamless loop keeps the whole window and still catches wobble"), L.WindowSec > 1.8f && L.FailureCodes.Contains(NormalCode));

		FWobbleCase MidJump = Jump;
		MidJump.bPassLoopMask = true;
		MidJump.LoopFrame = 45;
		const ADO_NS::FClothLowFreqWobbleStats M = RunWobble(MidJump);
		TestTrue(TEXT("1k No long enough stretch is reported, not passed as measured"), !M.bEvaluated && M.Note.Contains(TEXT("loops")));
	}
#endif

	// ============================================================================================================
	// 2. Cloth loft above upward-facing skin
	// ============================================================================================================
#if ADO_WITH_EXTREME_POSE_OPTICS
	{
		auto Loft = [](const FSurface& Skin, const FSurface& Cloth)
		{
			return ADO_NS::EvaluateUpwardSurfaceGravityLoft(BuildSheet(25, 25.0, Skin), BuildSheet(16, 24.5, Cloth));
		};
		auto Raise = [](const FSurface& F, double Cm) -> FSurface
		{
			return [F, Cm](double U, double V) { return F(U, V) + FVector(0.0, 0.0, Cm); };
		};
		const FSurface Dome = [](double U, double V) { return FVector(U, V, 100.0 - (U * U + V * V) / 50.0); };
		const FSurface Hollow = [](double U, double V) { return FVector(U, V, 100.0 - 4.0 * FMath::Exp(-(U * U) / 50.0)); };
		const FSurface Flat = [](double U, double V) { return FVector(U, V, 100.3); };

		TestTrue(TEXT("2a Resting cloth has no loft"), Loft(Dome, Raise(Dome, 0.3)).WorstPatchLoftMm < 5.0f);
		const ADO_NS::FUpwardSurfaceLoftResult Hover = Loft(Dome, Raise(Dome, 3.5));
		TestTrue(FString::Printf(TEXT("2b 35 mm hover is measured (%.1f)"), Hover.WorstPatchLoftMm), Hover.WorstPatchLoftMm > 28.0f && Hover.WorstPatchLoftMm < 36.0f);
		TestTrue(TEXT("2c Taut cloth over a 40 mm hollow is honest bridging"), Loft(Hollow, Flat).WorstPatchLoftMm < 8.0f);
		TestTrue(TEXT("2d Cloth hovering above a hollow is still caught"), Loft(Hollow, Raise(Flat, 3.5)).WorstPatchLoftMm > 25.0f);
		TestEqual(TEXT("2e Cloth 20 cm up is not resting cloth"), Loft(Dome, Raise(Dome, 20.0)).SampleCount, 0);

		ADO_NS::FActualGpuMeshReadbackData Under = BuildSheet(25, 25.0, Dome);
		for (FVector& Normal : Under.WorldNormals) Normal = -Normal;
		TestEqual(TEXT("2f Skin facing down is ignored"),
			ADO_NS::EvaluateUpwardSurfaceGravityLoft(Under, BuildSheet(16, 24.5, Raise(Dome, 3.5))).SampleCount, 0);

		// A hem hanging past a foot: cloth pinned along its top edge falls 60 degrees, 4 cm clear of skin with the same slope.
		const FSurface Hem = [](double U, double V) { return FVector(U * 0.5, V, 120.0 - 0.8660254 * (U + 24.5)); };
		const ADO_NS::FActualGpuMeshReadbackData HemSkin = BuildSheet(25, 24.5, Raise(Hem, -4.0));
		const ADO_NS::FActualGpuMeshReadbackData HemCloth = BuildSheet(16, 24.5, Hem);
		const ADO_NS::FActualGpuMeshReadbackData DomeSkin = BuildSheet(25, 25.0, Dome);
		const ADO_NS::FActualGpuMeshReadbackData DomeCloth = BuildSheet(16, 24.5, Raise(Dome, 3.5));
		TArray<FVector> HemPins;
		TArray<FVector> DomePins;
		for (const FVector& Point : HemCloth.WorldPositions) if (Point.Z > 119.9) HemPins.Add(Point);
		for (const FVector& Point : DomeCloth.WorldPositions) if (Point.X < -24.4) DomePins.Add(Point);
		TestTrue(TEXT("2i Setup: both cloths have pins"), HemPins.Num() > 0 && DomePins.Num() > 0);
		TestTrue(TEXT("2i Without pins the gap under a hem reads as loft"), ADO_NS::EvaluateUpwardSurfaceGravityLoft(HemSkin, HemCloth).WorstPatchLoftMm > 15.0f);
		TestTrue(TEXT("2i Cloth hanging from its pins is not loft"), ADO_NS::EvaluateUpwardSurfaceGravityLoft(HemSkin, HemCloth, {}, &HemPins).WorstPatchLoftMm < 5.0f);
		TestTrue(TEXT("2j Cloth held level by its pins is still loft"), ADO_NS::EvaluateUpwardSurfaceGravityLoft(DomeSkin, DomeCloth, {}, &DomePins).WorstPatchLoftMm > 28.0f);

		// Falls 50 cm from its pins, then runs level 3.5 cm above a lap. The lap skin starts 10 cm past the bend.
		const FSurface Lap = [](double U, double V) { const double S = U + 40.0; return FVector(FMath::Max(0.0, S - 50.0), V, 150.0 - FMath::Min(S, 50.0)); };
		const FSurface LapTop = [](double U, double V) { return FVector(15.0 + U / 3.0, V, 96.5); };
		const ADO_NS::FActualGpuMeshReadbackData LapCloth = BuildSheet(40, 40.0, Lap);
		TArray<FVector> LapPins;
		for (const FVector& Point : LapCloth.WorldPositions) if (Point.Z > 149.9) LapPins.Add(Point);
		const ADO_NS::FUpwardSurfaceLoftResult OverLap = ADO_NS::EvaluateUpwardSurfaceGravityLoft(BuildSheet(15, 15.0, LapTop), LapCloth, {}, &LapPins);
		TestTrue(FString::Printf(TEXT("2k A long fall does not excuse level cloth after it (%.1f)"), OverLap.WorstPatchLoftMm), LapPins.Num() > 0 && OverLap.WorstPatchLoftMm > 28.0f);

		// Hanging cloth that touches the skin, under a second layer 8 cm up. The outer layer must not be measured in its place.
		ADO_NS::FActualGpuMeshReadbackData TwoLayers = BuildSheet(16, 24.5, Raise(Hem, -3.7));
		TArray<FVector> InnerPins;
		for (const FVector& Point : TwoLayers.WorldPositions) if (Point.Z > 116.2) InnerPins.Add(Point);
		const ADO_NS::FActualGpuMeshReadbackData Outer = BuildSheet(16, 24.5, Raise(Hem, 4.0));
		const uint32 FirstOuter = static_cast<uint32>(TwoLayers.WorldPositions.Num());
		TwoLayers.WorldPositions.Append(Outer.WorldPositions);
		for (const uint32 Index : Outer.Indices) TwoLayers.Indices.Add(FirstOuter + Index);
		TestTrue(TEXT("2l An outer layer is not measured in place of the hanging one"),
			InnerPins.Num() > 0 && ADO_NS::EvaluateUpwardSurfaceGravityLoft(HemSkin, TwoLayers, {}, &InnerPins).WorstPatchLoftMm < 5.0f);

		const FString LoftCode(TEXT("EXTREME_POSE_UPWARD_SURFACE_GRAVITY_LOFT"));
		ADO_NS::FExtremePoseOpticsConfig Cfg;
		TArray<ADO_NS::FExtremePoseCheckpointSample> Cps;
		Cps.SetNum(4);
		for (int32 i = 0; i < Cps.Num(); ++i)
		{
			Cps[i].TimeSec = 0.5f * i;
			Cps[i].UpwardLoft.SampleCount = 200;
			Cps[i].UpwardLoft.WorstPatchLoftMm = (i == 1) ? 35.0f : 4.0f;
		}
		TestFalse(TEXT("2g One lofted checkpoint is a transient"),
			ADO_NS::EvaluateExtremePoseFromCheckpoints(Cps, 92.0f, 18.0f, true, Cfg).FailureCodes.Contains(LoftCode));
		Cps[2].UpwardLoft.WorstPatchLoftMm = 33.0f;
		const ADO_NS::FExtremePoseOpticsReport Held = ADO_NS::EvaluateExtremePoseFromCheckpoints(Cps, 92.0f, 18.0f, true, Cfg);
		TestTrue(TEXT("2h Loft held over two checkpoints fails"), Held.FailureCodes.Contains(LoftCode));
		TestTrue(TEXT("2h Sustained loft is the level held by both"), FMath::IsNearlyEqual(Held.SustainedUpwardSurfaceLoftMm, 33.0f, 0.1f));
	}
#endif

	// ============================================================================================================
	// 3. Cost paid while out of view
	// ============================================================================================================
#if ADO_WITH_PERF_OPTICS
	{
		const ADO_NS::FComponentPerfDeltaConfig Cfg;
		ADO_NS::FComponentPerfDeltaReport R;
		TestFalse(TEXT("3a Not measured never fails the gate"), ADO_NS::EvaluateOffFrustumCost(Cfg, R));
		TestEqual(TEXT("3a Bucket"), R.OffFrustumCostBucket, FString(TEXT("NotMeasured")));

		R.bOffFrustumProbeValid = true;
		R.OffFrustumAddedFrameMs = 20.0f;
		R.OffFrustumAddedGpuMs = 18.0f;
		R.OffFrustumRayTracingDeltaGpuMs = 15.0f;
		R.OffFrustumShadowDeltaGpuMs = 2.0f;
		TestTrue(TEXT("3b A 20 ms out-of-view cost fails"), ADO_NS::EvaluateOffFrustumCost(Cfg, R));
		TestEqual(TEXT("3b Bucket"), R.OffFrustumCostBucket, FString(TEXT("RayTracing")));

		R.OffFrustumClothSimDeltaGameThreadMs = 17.0f;
		ADO_NS::EvaluateOffFrustumCost(Cfg, R);
		TestEqual(TEXT("3c Bucket"), R.OffFrustumCostBucket, FString(TEXT("ClothSim")));

		TestFalse(TEXT("3c2 Steady cost is trusted"), ADO_NS::IsOffFrustumMeasurementUnsteady(6.4f, 1.5f, 1.6f, 3.0f));
		TestFalse(TEXT("3c2 Small drift that cannot change the verdict is trusted"), ADO_NS::IsOffFrustumMeasurementUnsteady(1.6f, 1.5f, 3.5f, 3.0f));
		TestFalse(TEXT("3c2 A borderline cost with ordinary noise is trusted"), ADO_NS::IsOffFrustumMeasurementUnsteady(4.55f, 1.5f, 1.6f, 3.0f));
		TestTrue(TEXT("3c2 Hidden runs that disagree on the verdict are not trusted"), ADO_NS::IsOffFrustumMeasurementUnsteady(6.4f, 1.5f, 16.9f, 3.0f));
		TestTrue(TEXT("3c2 Equipped much faster than both hidden runs is not trusted"), ADO_NS::IsOffFrustumMeasurementUnsteady(6.4f, 15.0f, 16.9f, 3.0f));

		TestEqual(TEXT("3c3 A fast frame still steps 1/60 s"), ADO_NS::ComputePlayStepSeconds(4.0f, 2.0f, 9.0f), 1.0f / 60.0f, 1.0e-5f);
		TestEqual(TEXT("3c3 A slow game thread lengthens the step"), ADO_NS::ComputePlayStepSeconds(50.0f, 8.0f, 24.0f), 0.05f, 1.0e-5f);
		TestEqual(TEXT("3c3 A slow GPU lengthens the step"), ADO_NS::ComputePlayStepSeconds(5.0f, 8.0f, 40.0f), 0.04f, 1.0e-5f);
		TestEqual(TEXT("3c3 A hitch cannot run away"), ADO_NS::ComputePlayStepSeconds(900.0f, 0.0f, 0.0f), 0.1f, 1.0e-5f);

		// Shape of a real dress: 3 ms of GPU skin-cache work next to 20 ms of CPU cloth simulation.
		{
			ADO_NS::FPerfGpuPassEntry Pass;
			Pass.EventName = TEXT("ClothSkinContact");
			Pass.FullPath = TEXT("Scene/ClothSkinContact");
			Pass.ExclusiveSelfMs = 3.0f;
			Pass.InclusiveMs = 3.0f;
			Pass.DispatchCount = 1;
			ADO_NS::FPerfGpuPassEntry Base = Pass;
			Base.EventName = TEXT("BasePass");
			Base.FullPath = TEXT("Scene/BasePass");
			ADO_NS::FComponentPerfDeltaReport Dress;
			Dress.bUsedHardwareRhi = true;
			Dress.bHasActiveClothSim = true;
			Dress.AddedFrameMs = 5.0f;
			Dress.AddedGpuMs = 3.2f;
			Dress.AddedGameThreadMs = 21.0f;
			Dress.ClothSimOnlyDeltaGameThreadMs = 20.5f;
			ADO_NS::EvaluateComponentPerfPassDeltasAndBucket({ Base, Pass }, { Base }, Dress);
			TestTrue(TEXT("3c4 The GPU pass is still reported"), Dress.AddedSceneExtensionOrSkinCacheGpuMs >= 2.9f);
			TestEqual(TEXT("3c4 The larger CPU simulation cost is named"), Dress.PrimaryCostBucket, FString(TEXT("ChaosClothCpu")));
		}

		UAgentDataOpticsSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
		TestNotNull(TEXT("UAgentDataOpticsSubsystem available"), Sub);
		if (!Sub) return false;

		FPreviewScene Scene(FPreviewScene::ConstructionValues().SetCreatePhysicsScene(false));
		AActor* Actor = Scene.GetWorld()->SpawnActor<AActor>();
		UStaticMeshComponent* Comp = NewObject<UStaticMeshComponent>(Actor, TEXT("Wave11PerfCube"));
		Comp->SetStaticMesh(LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube")));
		Actor->SetRootComponent(Comp);
		Comp->RegisterComponent();
		const bool bCastShadowBefore = (Comp->CastShadow != 0);
		const bool bRayTracedBefore = (Comp->bVisibleInRayTracing != 0);

		const FADOComponentPerfDeltaReport Live = Sub->RunComponentVisibilityPerformanceDeltaOptics(
			Comp, 1, 3, 50.0f, 50.0f, 50.0f, 0.0f, true, false, FVector::ZeroVector, FRotator::ZeroRotator, 60.0f, 1, true, 50.0f);
		TestTrue(FString::Printf(TEXT("3d Live off-frustum probe ran (code=%s note=%s bucket=%s added=%.2fms)"),
			*Live.FailureCode, *Live.OffFrustumNote, *Live.OffFrustumCostBucket, Live.OffFrustumAddedFrameMs),
			Live.bPassed && Live.bOffFrustumProbeValid && Live.OffFrustumCostBucket != TEXT("NotMeasured"));
		TestTrue(TEXT("3d Visibility, shadow and ray tracing flags restored"),
			Comp->IsVisible() && (Comp->CastShadow != 0) == bCastShadowBefore && (Comp->bVisibleInRayTracing != 0) == bRayTracedBefore);

		const FADOComponentPerfDeltaReport Skipped = Sub->RunComponentVisibilityPerformanceDeltaOptics(
			Comp, 1, 3, 50.0f, 50.0f, 50.0f, 0.0f, true, false, FVector::ZeroVector, FRotator::ZeroRotator, 60.0f, 1, false);
		TestFalse(TEXT("3e The probe can be switched off"), Skipped.bOffFrustumProbeValid);
		Actor->Destroy();
	}
#endif

	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS

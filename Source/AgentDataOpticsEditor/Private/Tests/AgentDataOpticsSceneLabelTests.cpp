// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Calibration test for RunSceneLabelDataOptics, on a throwaway game world: one clear label, and one for each fault.
// Letter size, overlap and HUD cover are checked under -NullRHI too; contrast and hidden parts need a graphics card.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "ADO/ADO_SceneLabels.h"
#include "AgentDataOpticsSubsystem.h"

#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Components/Border.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/TextBlock.h"
#include "Components/TextRenderComponent.h"
#include "Components/WidgetComponent.h"
#include "Editor.h"
#include "Engine/DirectionalLight.h"
#include "Engine/Engine.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/TextRenderActor.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/RotatingMovementComponent.h"
#include "GameFramework/WorldSettings.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/App.h"
#include "Misc/Paths.h"
#include "RHI.h"
#include "UObject/StrongObjectPtr.h"

#if ADO_WITH_SCENE_LABELS && ADO_WITH_UMG_HUD

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FADOSceneLabelTest,
	"AgentDataOptics.SceneLabels.Readability",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FADOSceneLabelTest::RunTest(const FString& Parameters)
{
	UAgentDataOpticsSubsystem* Sub = GEditor ? GEditor->GetEditorSubsystem<UAgentDataOpticsSubsystem>() : nullptr;
	UStaticMesh* Cube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
	UMaterialInterface* Plain = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, /*bInformEngineOfWorld=*/false);
	if (!TestNotNull(TEXT("Subsystem"), Sub) || !TestNotNull(TEXT("Cube"), Cube) || !TestNotNull(TEXT("Material"), Plain) || !TestNotNull(TEXT("World"), World)) return false;
	GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
	World->InitializeActorsForPlay(FURL());

	// The camera sits at the origin and looks along X. At 5 m, one cm is 1.92 pixels.
	ACameraActor* Camera = World->SpawnActor<ACameraActor>();
	Camera->GetCameraComponent()->SetFieldOfView(90.0f);
	// Fixed exposure: auto exposure turns the nearly black wall grey.
	FPostProcessSettings& Look = Camera->GetCameraComponent()->PostProcessSettings;
	Look.bOverride_AutoExposureMethod = true;
	Look.AutoExposureMethod = AEM_Manual;
	Look.bOverride_AutoExposureApplyPhysicalCameraExposure = true;
	Look.AutoExposureApplyPhysicalCameraExposure = false;
	Look.bOverride_AutoExposureBias = true;
	Look.AutoExposureBias = 0.0f;
	ADirectionalLight* Sun = World->SpawnActor<ADirectionalLight>();
	Sun->SetMobility(EComponentMobility::Movable);
	Sun->GetLightComponent()->SetCastShadows(false);

	auto AddBox = [&](const TCHAR* Label, const FVector& Where, const FVector& SizeCm, float Shade)
	{
		AStaticMeshActor* Box = World->SpawnActor<AStaticMeshActor>();
		Box->SetActorLabel(Label);
		Box->SetMobility(EComponentMobility::Movable);
		UStaticMeshComponent* Mesh = Box->GetStaticMeshComponent();
		Mesh->SetStaticMesh(Cube);
		Mesh->SetCastShadow(false);
		UMaterialInstanceDynamic* Paint = Mesh->CreateDynamicMaterialInstance(0, Plain);
		Paint->SetVectorParameterValue(TEXT("Color"), FLinearColor(Shade, Shade, Shade));
		Box->SetActorLocation(Where);
		Box->SetActorScale3D(SizeCm / 100.0);
		return Box;
	};
	auto AddText = [&](const TCHAR* Label, const TCHAR* Words, float Y, float Z, float SizeCm)
	{
		ATextRenderActor* Actor = World->SpawnActor<ATextRenderActor>();
		Actor->SetActorLabel(Label);
		UTextRenderComponent* Text = Actor->GetTextRender();
		Text->SetMobility(EComponentMobility::Movable);
		Text->SetHorizontalAlignment(EHTA_Center);
		Text->SetVerticalAlignment(EVRTA_TextCenter);
		Text->SetTextRenderColor(FColor::White);
		Text->SetWorldSize(SizeCm);
		Text->SetText(FText::FromString(Words));
		Actor->SetActorLocationAndRotation(FVector(500.0, Y, Z), FRotator(0.0, 180.0, 0.0)); // its front faces the camera
		return Actor;
	};
	AddBox(TEXT("DarkWall"), FVector(700.0, 0.0, 0.0), FVector(20.0, 1800.0, 1200.0), 0.01f);
	AddText(TEXT("ClearLabel"), TEXT("DEPOT"), -330.0f, 150.0f, 40.0f);
	World->GetWorldSettings()->NotifyBeginPlay();

	const bool bGpu = !GUsingNullRHI && FApp::CanEverRender();
	auto Judge = [&](float Seconds, const TCHAR* Png)
	{
		const FADOSceneLabelReport R = Sub->RunSceneLabelDataOptics(Seconds, 13, 18.0f, 3.0f, Camera, FPaths::AutomationTransientDir() / Png);
		AddInfo(R.SummaryLog);
		return R;
	};
	{
		const FADOSceneLabelReport R = Judge(0.0f, TEXT("ado_labels_clear.png"));
		if (TestEqual(TEXT("One label found"), R.Labels.Num(), 1))
		{
			TestTrue(TEXT("The clear label has no faults"), R.Labels[0].FailureCodes.IsEmpty());
			TestEqual(TEXT("Its height is measured"), R.Labels[0].SmallestTextPxAt1080p, 76.8f, 2.0f);
			TestEqual(TEXT("Contrast is measured with a graphics card only"), R.Labels[0].bContrastMeasured, bGpu);
		}
		TestEqual(TEXT("A clear label passes, but not unmeasured"), R.FailureCode, FString(bGpu ? TEXT("NONE") : TEXT("LABELS_REQUIRES_HARDWARE_RHI")));
	}

	AddBox(TEXT("PaleSign"), FVector(560.0, -60.0, 150.0), FVector(10.0, 220.0, 120.0), 0.95f);
	AddText(TEXT("PaleLabel"), TEXT("DEPOT"), -60.0f, 150.0f, 40.0f);
	AddText(TEXT("TinyLabel"), TEXT("DEPOT"), 150.0f, 150.0f, 5.0f);
	AddText(TEXT("OverlapA"), TEXT("SMELTER"), -200.0f, -150.0f, 40.0f);
	AddText(TEXT("OverlapB"), TEXT("REACTOR"), -150.0f, -140.0f, 40.0f);
	AddText(TEXT("TurnedLabel"), TEXT("DEPOT"), 250.0f, -120.0f, 40.0f);
	// A box that goes round a post just in front of that label, once every three seconds.
	{
		AActor* Post = World->SpawnActor<AActor>();
		USceneComponent* Root = NewObject<USceneComponent>(Post);
		Post->SetRootComponent(Root);
		Root->RegisterComponent();
		Post->SetActorLocation(FVector(420.0, 340.0, -100.0));
		AStaticMeshActor* Box = AddBox(TEXT("SpinningBox"), FVector(420.0, 210.0, -100.0), FVector(40.0, 90.0, 60.0), 0.05f);
		Box->AttachToActor(Post, FAttachmentTransformRules::KeepWorldTransform);
		URotatingMovementComponent* Spin = NewObject<URotatingMovementComponent>(Post);
		Spin->RotationRate = FRotator(0.0, 120.0, 0.0);
		Spin->SetUpdatedComponent(Root);
		Spin->RegisterComponent();
	}
	{
		const FADOSceneLabelReport R = Judge(3.0f, TEXT("ado_labels_faults.png"));
		TestEqual(TEXT("All six labels found"), R.Labels.Num(), 6);
		TestEqual(TEXT("Every sample was taken"), R.SampleCount, 13);
		auto Codes = [&R](const TCHAR* Actor)
		{
			const FADOSceneLabelResult* L = R.Labels.FindByPredicate([Actor](const FADOSceneLabelResult& X) { return X.ActorLabel == Actor; });
			return L ? FString::Join(L->FailureCodes, TEXT(",")) : FString(TEXT("missing"));
		};
		TestEqual(TEXT("Clear"), Codes(TEXT("ClearLabel")), FString());
		TestEqual(TEXT("Tiny"), Codes(TEXT("TinyLabel")), FString(TEXT("LABEL_TOO_SMALL")));
		TestEqual(TEXT("Overlap A"), Codes(TEXT("OverlapA")), FString(TEXT("LABELS_OVERLAP")));
		TestEqual(TEXT("Overlap B"), Codes(TEXT("OverlapB")), FString(TEXT("LABELS_OVERLAP")));
		TestEqual(TEXT("Pale on pale"), Codes(TEXT("PaleLabel")), FString(bGpu ? TEXT("LABEL_LOW_CONTRAST") : TEXT("")));
		TestEqual(TEXT("Hidden part of each turn"), Codes(TEXT("TurnedLabel")), FString(bGpu ? TEXT("LABEL_HIDDEN_BY_OBJECT") : TEXT("")));
		if (const FADOSceneLabelResult* Turned = R.Labels.FindByPredicate([](const FADOSceneLabelResult& X) { return X.ActorLabel == TEXT("TurnedLabel"); }); bGpu && Turned)
		{
			TestEqual(TEXT("What hides it is named"), Turned->HiddenBy, FString(TEXT("SpinningBox")));
			TestTrue(FString::Printf(TEXT("It is hidden for part of the time (%.2f)"), Turned->HiddenSampleShare), Turned->HiddenSampleShare > 0.0f && Turned->HiddenSampleShare < 0.7f);
		}
	}

	// A widget panel in the world: its text is judged against the panel, not against what is behind the panel.
	for (const bool bDim : { false, true })
	{
		AActor* Sign = World->SpawnActor<AActor>();
		Sign->SetActorLabel(TEXT("WidgetSign"));
		UTextBlock* Words = NewObject<UTextBlock>(Sign);
		Words->SetText(FText::FromString(TEXT("DOCKING BAY")));
		FSlateFontInfo Font = Words->GetFont();
		Font.Size = 30.0f;
		Words->SetFont(Font);
		Words->SetColorAndOpacity(FSlateColor(bDim ? FLinearColor(0.045f, 0.045f, 0.045f) : FLinearColor::White));
		UBorder* Panel = NewObject<UBorder>(Sign);
		const TStrongObjectPtr<UBorder> KeepPanel(Panel); // the widget component holds only its Slate half, which draws a brush inside this object
		Panel->SetBrushColor(FLinearColor(0.02f, 0.02f, 0.02f, 1.0f));
		Panel->SetContent(Words);
		UWidgetComponent* Widget = NewObject<UWidgetComponent>(Sign);
		Sign->SetRootComponent(Widget);
		Widget->SetMobility(EComponentMobility::Movable);
		Widget->SetBlendMode(EWidgetBlendMode::Opaque);
		Widget->SetDrawSize(FVector2D(300.0, 80.0));
		Widget->SetTickWhenOffscreen(true); // no player's view ever shows it, which would stop it redrawing
		Widget->SetSlateWidget(Panel->TakeWidget());
		Widget->RegisterComponentWithWorld(World);
		Sign->SetActorLocationAndRotation(FVector(400.0, 0.0, 20.0), FRotator(0.0, 180.0, 0.0));
		for (int32 i = 0; i < 3; ++i) World->Tick(LEVELTICK_All, 0.03f); // its first ticks lay the widget out and draw it
		// The first scene render after a render target is made clears it. This check steps play, so the widget draws again.
		Judge(1.0f, TEXT("ado_labels_widget_first.png"));
		const FADOSceneLabelReport R = Judge(1.0f, bDim ? TEXT("ado_labels_widget_dim.png") : TEXT("ado_labels_widget.png"));
		const FADOSceneLabelResult* L = R.Labels.FindByPredicate([](const FADOSceneLabelResult& X) { return X.ActorLabel == TEXT("WidgetSign"); });
		if (bGpu && TestNotNull(TEXT("The widget's text is found"), L))
		{
			TestEqual(FString::Printf(TEXT("Widget text contrast %.1f, dim=%d"), L->LowestContrast, bDim), L->FailureCodes.Contains(TEXT("LABEL_LOW_CONTRAST")), bDim);
		}
		Sign->Destroy();
	}

	// A HUD panel over the clear label, and which actors it covers.
	{
		const ADO_NS::FHudPanel Panel{ TEXT("SidePanel"), FBox2f(FVector2f(0.0f, 0.0f), FVector2f(500.0f, 500.0f)) };
		ADO_NS::FLabelView View;
		TArray<AActor*> Actors;
		for (const TCHAR* Name : { TEXT("ClearLabel"), TEXT("TinyLabel") })
		{
			for (AActor* Actor : World->PersistentLevel->Actors)
			{
				if (Actor && Actor->GetActorLabel() == Name) Actors.Add(Actor);
			}
		}
		const TArray<ADO_NS::FHudCoveredActor> Covered = ADO_NS::FindActorsBehindHud(Actors, { Panel }, View);
		if (TestEqual(TEXT("Both actors are reported"), Covered.Num(), 2))
		{
			TestTrue(TEXT("The covered one comes first, with the panel's name"), Covered[0].ActorLabel == TEXT("ClearLabel") && Covered[0].CoveredShare > 0.9f && Covered[0].Panels.Contains(TEXT("SidePanel")));
			TestTrue(TEXT("The other is in the clear"), Covered[1].bOnScreen && Covered[1].CoveredShare == 0.0f);
		}
		TestEqual(TEXT("No HUD to judge without a player's view"), Sub->RunHudCoverDataOptics(Actors, NAME_None, 0.5f, World).FailureCode, FString(TEXT("HUD_COVER_NO_VIEW")));
	}

	// Text hangs from, stands on or is centered on its actor. The box has to follow the letters: if it didn't,
	// these two would overlap and their contrast would be read from the empty wall.
	{
		for (TActorIterator<ATextRenderActor> It(World); It; ++It) It->Destroy();
		AddText(TEXT("StandingLabel"), TEXT("DEPOT"), -300.0f, 0.0f, 40.0f)->GetTextRender()->SetVerticalAlignment(EVRTA_TextBottom);
		AddText(TEXT("HangingLabel"), TEXT("DEPOT"), -300.0f, -4.0f, 40.0f)->GetTextRender()->SetVerticalAlignment(EVRTA_TextTop);
		const FADOSceneLabelReport R = Judge(0.0f, TEXT("ado_labels_alignment.png"));
		TestEqual(TEXT("Both aligned labels found"), R.Labels.Num(), 2);
		for (const FADOSceneLabelResult& L : R.Labels)
		{
			TestTrue(FString::Printf(TEXT("%s has no faults (%s)"), *L.ActorLabel, *FString::Join(L.FailureCodes, TEXT(","))), L.FailureCodes.IsEmpty());
			TestTrue(FString::Printf(TEXT("%s: contrast %.1f is read from its letters"), *L.ActorLabel, L.LowestContrast), !bGpu || L.LowestContrast > 3.0f);
		}
	}

	// White text half over the pale sign and half over the dark wall: the readable half doesn't make up for the other.
	if (bGpu)
	{
		for (TActorIterator<ATextRenderActor> It(World); It; ++It) It->Destroy();
		AddText(TEXT("HalfLabel"), TEXT("HHHHHHHH"), 45.0f, 130.0f, 30.0f);
		const FADOSceneLabelReport R = Judge(0.0f, TEXT("ado_labels_half.png"));
		if (TestEqual(TEXT("Half label found"), R.Labels.Num(), 1))
		{
			TestTrue(TEXT("Half a label lost in the background fails"), R.Labels[0].FailureCodes.Contains(TEXT("LABEL_LOW_CONTRAST")));
			TestTrue(FString::Printf(TEXT("The lost share is reported (%.2f)"), R.Labels[0].MostDimShare), R.Labels[0].MostDimShare > 0.3f && R.Labels[0].MostDimShare < 0.7f);
		}
	}

	World->EndPlay(EEndPlayReason::Quit);
	GEngine->DestroyWorldContext(World);
	World->DestroyWorld(/*bInformEngineOfWorld=*/false);
	return true;
}

#endif // ADO_WITH_SCENE_LABELS && ADO_WITH_UMG_HUD
#endif // WITH_DEV_AUTOMATION_TESTS

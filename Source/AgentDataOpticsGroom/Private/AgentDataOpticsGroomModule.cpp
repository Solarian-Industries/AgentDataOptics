// Copyright Solarian Industries LLC. MIT License.
// Optional LoadingPhase=None adapter module for Unreal Engine's built-in HairStrands plugin.
// Dynamically loaded by AgentDataOpticsEditor ONLY when HairStrands is enabled in the project.

#include "ADO/ADO_GroomImpl.inl"
#include "ADO/ADO_OptionalBackends.h"

#include "Modules/ModuleManager.h"

class FAgentDataOpticsGroomModule : public IModuleInterface
{
public:
	virtual void StartupModule() override
	{
		ADO_NS::FGroomBackendHooks Hooks;
		Hooks.InspectGroom = &ADO_NS::GroomImpl::InspectGroomDataOpticsImpl;
		Hooks.ReadStrands = &ADO_NS::GroomImpl::ReadActualGpuGroomStrandsImpl;
		Hooks.InspectGroomAsset = &ADO_NS::GroomImpl::InspectGroomAssetImpl;
		ADO_NS::RegisterGroomBackend(Hooks);
	}

	virtual void ShutdownModule() override
	{
		ADO_NS::UnregisterGroomBackend();
	}
};

IMPLEMENT_MODULE(FAgentDataOpticsGroomModule, AgentDataOpticsGroom)

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "PreviewScene.h"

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

#endif // WITH_DEV_AUTOMATION_TESTS
